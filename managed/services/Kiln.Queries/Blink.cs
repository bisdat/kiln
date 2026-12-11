// SPDX-License-Identifier: MIT
// A line of sight by what counts as in the way (Queries.LineOfSightBetween), and a teleport that checks its way and its
// landing first (Blink). Since 0.2.0-dev.32.37 (More Spells' Blink; docs/kiln/services/queries.md, "Blink").
namespace Kiln;

/// <summary>What stands in the way of a line of sight (<see cref="Queries.LineOfSightBetween"/>). Since 0.2.0-dev.32.37.</summary>
public enum LineOfSight
{
    /// <summary>Voxels: terrain and building voxels (walls, floors, roofs), as a voxel ray sees them.</summary>
    Voxels = 0,
    /// <summary>Voxels, and the game's doors, gates and hatches by their state: a closed (or closing) one is in the way, an
    /// open one is not. Needs <c>queries.doors</c>. Nothing else of the game's colliders is counted: props, furniture,
    /// chests, plants, creatures and players do not stop it, since Kiln has no ray against those (they are physics shapes,
    /// not voxels). JSON <c>"doors"</c>.</summary>
    Doors = 1,
}

public static partial class Queries
{
    /// <summary>Whether anything of <paramref name="sight"/> stands between two points, and how far along (since
    /// 0.2.0-dev.32.37). <see cref="LineOfSight.Voxels"/> is <see cref="VoxelLineOfSightBetween"/>;
    /// <see cref="LineOfSight.Doors"/> also counts closed doors, gates and hatches (nothing else: no props or creatures).
    /// Not <see cref="VoxelSightResult.Visible"/>:
    /// <see cref="VoxelSightResult.BlockedAt"/> is the metres to the nearest thing in the way, a voxel surface
    /// (<see cref="VoxelSightResult.Obstruction"/>) or a closed door (<see cref="VoxelSightResult.Door"/>). Not
    /// <see cref="VoxelSightResult.Ok"/>: nothing is known (a ray's reasons; with <see cref="LineOfSight.Doors"/> also
    /// <c>DoorStateUnknown</c> or <c>DoorShapeUnknown</c> for a door Kiln cannot judge before anything else in the way, and
    /// <c>DoorIndexUnavailable</c>). One ray of the step's shared budget.</summary>
    /// <exception cref="ArgumentException">A coordinate is not finite, the two points are the same or more than
    /// <see cref="MaxRayLength"/> apart, or <paramref name="sight"/> is no <see cref="LineOfSight"/>.</exception>
    /// <exception cref="KilnUnavailableException"><c>queries.line_of_sight</c> is off; with <see cref="LineOfSight.Doors"/>,
    /// also when <c>queries.doors</c> is.</exception>
    /// <exception cref="InvalidOperationException">Not on the tick thread, or inside a world program's update, a wrap
    /// stage or a game system hook.</exception>
    /// <example><code>
    /// var way = Queries.LineOfSightBetween(chest, target, LineOfSight.Doors);
    /// var blocked = way.Ok &amp;&amp; !way.Visible;   // way.BlockedAt: metres out; way.Door: a closed door, else a wall
    /// </code></example>
    [ServerOnly, TickThreadOnly, RequiresCapability("queries.line_of_sight")]
    public static VoxelSightResult LineOfSightBetween(WorldPosition from, WorldPosition to, LineOfSight sight = LineOfSight.Voxels, byte realm = 0)
    {
        const string api = "Queries.LineOfSightBetween";
        Services.RequireTickThread(api);
        if (!Enum.IsDefined(sight)) throw new ArgumentException($"{api}: {(int)sight} is no LineOfSight", nameof(sight));
        QueriesCaps.Require(QueriesCaps.LineOfSight);
        var layout = sight == LineOfSight.Doors ? Doors.Layout(api) : null;
        RayRules.Require(from, to, api);
        var doors = layout is null ? default : DoorSight.On(from, to, EntityId.None, EntityId.None, layout);
        var ray = Ray(from, to, realm, QueriesCaps.LineOfSight, api);
        return SightAnswer(ray, doors, Blink.Distance(from, to));
    }

    /// <summary>The answer of <see cref="LineOfSightBetween"/> from its ray and its doors (pure; tests).</summary>
    internal static VoxelSightResult SightAnswer(VoxelRayResult ray, DoorSight.Answer doors, double length)
    {
        if (!ray.Ok) return new VoxelSightResult(false, ray.Reason, false, null);
        double? wall = ray.Hit?.Distance;
        double? door = doors.Closed is { } c ? c.T * length : null;
        var blocked = (wall, door) switch
        {
            ({ } w, { } d) => Math.Min(w, d),
            ({ } w, null) => w,
            (null, { } d) => d,
            _ => (double?)null,
        };
        // a door Kiln cannot judge before anything else in the way: not known
        if (doors.Incomplete) return new VoxelSightResult(false, "DoorIndexUnavailable", false, null);
        if (doors.Unknown is { } u && (blocked is not { } b || u.T * length < b))
            return new VoxelSightResult(false, u.State == DoorOpenState.Unknown ? "DoorStateUnknown" : "DoorShapeUnknown", false, null)
            { Door = DoorReads.Result(u.Door, u.State, u.Why, isDoor: true) };
        if (blocked is not { } at) return new VoxelSightResult(true, null, true, null);
        if (wall is { } w2 && w2 <= at) return new VoxelSightResult(true, null, false, ray.Hit) { BlockedAt = at };
        var closed = doors.Closed!.Value;
        return new VoxelSightResult(true, null, false, null) { Door = DoorReads.Result(closed.Door, closed.State, closed.Why, isDoor: true), BlockedAt = at };
    }
}

/// <summary>How a <see cref="Blink"/> finds its footing (<see cref="BlinkOptions.FindGround"/>). Since 0.2.0-dev.32.37.</summary>
public enum GroundSearch
{
    /// <summary>Kiln's: straight down from the (stopped) destination, at most <see cref="BlinkOptions.MaxGroundOffset"/>, through
    /// the sight check, so the landing stays on the checked way; no ground there refuses the blink. The default: it fails closed.</summary>
    Below = 0,
    /// <summary>The game's own search, as fast travel lands: the nearest walkable spot within about 10 m, up, down or round a
    /// corner (off the checked way: on a roof, the far side of a thin wall); with none, the entity stands at the destination,
    /// in the air too. Never refuses. What a blocks teleport did before this option.</summary>
    Game = 1,
    /// <summary>None: the entity stands exactly at the (stopped) destination, in the air too.</summary>
    Off = 2,
}

/// <summary>Why a <see cref="Blink"/> did not move its entity. Since 0.2.0-dev.32.37.</summary>
public enum BlinkRefusal
{
    /// <summary>Not refused: it moved (<see cref="Blink.To"/>) or would move (<see cref="Blink.Check"/>).</summary>
    None = 0,
    /// <summary>Something of <see cref="BlinkOptions.Sight"/> is in the way: with <see cref="BlinkOptions.StopShort"/> off,
    /// anywhere on the way; with it on, so close that there is no room to move.</summary>
    Blocked = 1,
    /// <summary>No ground within <see cref="BlinkOptions.MaxGroundOffset"/> below the landing.</summary>
    NoGround = 2,
    /// <summary>The way or the landing is outside the realm's voxel grid (the ray's <c>OutOfGrid</c>).</summary>
    OutOfBounds = 3,
    /// <summary>The way or the ground could not be read now (not loaded, the step's ray budget spent, a door Kiln cannot
    /// judge, longer than a ray reaches), or the entity has no position. Ask again later.</summary>
    NotKnown = 4,
    /// <summary>The checks passed but the game's teleport did not move it (<see cref="BlinkResult.Teleport"/> says why).</summary>
    NotMoved = 5,
}

/// <summary>How a <see cref="Blink"/> checks its way and its landing. The defaults are the blocks' teleport's and fail closed:
/// the way has to be clear of voxels (it stops short of a wall), and there has to be ground within 10 m below. Since
/// 0.2.0-dev.32.37.</summary>
public sealed record BlinkOptions
{
    /// <summary>The defaults.</summary>
    public static readonly BlinkOptions Default = new();

    /// <summary>What counts as in the way on the line from the entity's chest (1.5 m above its position) to 1 m above the
    /// destination (<see cref="Queries.LineOfSightBetween"/>): <see cref="LineOfSight.Voxels"/> (the default), or
    /// <see cref="LineOfSight.Doors"/> for closed doors, gates and hatches too (not props or creatures). Null: no check,
    /// straight there through what is between. The check also keeps a modified client's camera from aiming a blink through a wall.</summary>
    public LineOfSight? Sight { get; init; } = LineOfSight.Voxels;

    /// <summary>True (the default): when something is in the way the move stops 0.6 m short of it, and is refused only when
    /// that leaves less than 0.5 m to move. False: anything in the way refuses it (<see cref="BlinkRefusal.Blocked"/>).</summary>
    public bool StopShort { get; init; } = true;

    /// <summary>How it finds its footing: <see cref="GroundSearch.Below"/> (the default; Kiln's, straight down at most
    /// <see cref="MaxGroundOffset"/>, refused with none), <see cref="GroundSearch.Game"/> (the game's search, never refused) or
    /// <see cref="GroundSearch.Off"/>.</summary>
    public GroundSearch FindGround { get; init; } = GroundSearch.Below;

    /// <summary>Metres, 0 to 100 (default 10, about the game's own search): how far below the (stopped) destination
    /// <see cref="GroundSearch.Below"/> looks, by a ray of <see cref="Sight"/>'s kind (voxels when Sight is off). No ground
    /// within it refuses the blink (<see cref="BlinkRefusal.NoGround"/>).</summary>
    public double MaxGroundOffset { get; init; } = DefaultGroundOffset;

    /// <summary>The default <see cref="MaxGroundOffset"/>, in metres.</summary>
    public const double DefaultGroundOffset = 10;  // kiln-game-value: not a game value: Kiln's own API default (about the reach of the game's ground search, not read from it)

    /// <summary>The realm the rays are cast in. 0: the overworld.</summary>
    public byte Realm { get; init; }
}

/// <summary>What a <see cref="Blink"/> did, or would do. Since 0.2.0-dev.32.37.</summary>
/// <param name="Refusal">Why it was refused; <see cref="BlinkRefusal.None"/> when it was not.</param>
/// <param name="Entity">The entity.</param>
/// <param name="Asked">The destination asked for.</param>
/// <param name="Landing">Where Kiln sends it after the checks (before the game's ground search with
/// <see cref="GroundSearch.Game"/>); null when refused before.</param>
/// <param name="Reason">Why it was refused, in words; null when not.</param>
public sealed record BlinkResult(BlinkRefusal Refusal, EntityId Entity, WorldPosition Asked, WorldPosition? Landing, string? Reason) : IKilnResult
{
    /// <summary>The game's teleport, when <see cref="Blink.To"/> got that far: where the entity ended.</summary>
    public TeleportResult? Teleport { get; init; }

    /// <summary>Not refused: <see cref="Blink.Check"/> would move it, <see cref="Blink.To"/> moved it.</summary>
    public bool Ok => Refusal == BlinkRefusal.None;

    /// <summary>One line: where it went, or why not.</summary>
    public override string ToString() => Ok
        ? Teleport is { } t ? $"blinked {Entity}: {t}" : $"{Entity} can blink to {Landing}"
        : $"{Entity} not blinked ({Refusal}): {Reason}";
}

/// <summary>A teleport that checks first (since 0.2.0-dev.32.37): the way from the entity's chest to the destination
/// (<see cref="BlinkOptions.Sight"/>), stopping short of what is in the way or refusing, then the footing
/// (<see cref="BlinkOptions.FindGround"/>), then the game's own teleport (<see cref="Teleport.To"/>). What it cannot check now
/// it refuses (fails closed). What the blocks'
/// <c>teleport</c> effect does. A refusal is an answer, never an exception. Server, tick thread.</summary>
[ServerOnly]
public static class Blink
{
    /// <summary>Metres a stopped move keeps from what is in its way.</summary>
    public const double StopShortMetres = 0.6;
    /// <summary>A stopped move shorter than this many metres is refused (<see cref="BlinkRefusal.Blocked"/>).</summary>
    public const double MinMoveMetres = 0.5;
    /// <summary>The largest <see cref="BlinkOptions.MaxGroundOffset"/>.</summary>
    public const double MaxGroundOffsetLimit = 100;
    internal const double Chest = 1.5, Lift = 1, AboveGround = 0.05;

    /// <summary>Where <paramref name="entity"/> would land if it blinked to <paramref name="to"/> now, or why it would not:
    /// the checks of <see cref="To"/> without the move. Uses one or two rays of the step's shared budget.</summary>
    /// <exception cref="ArgumentException"><paramref name="to"/> is not finite, or the options are out of range.</exception>
    /// <exception cref="KilnUnavailableException">The rays the options need are off (<c>queries.line_of_sight</c>, with
    /// <see cref="LineOfSight.Doors"/> <c>queries.doors</c>).</exception>
    /// <exception cref="InvalidOperationException">Not on the tick thread, or inside a world program's update.</exception>
    [TickThreadOnly, RequiresCapability("queries.line_of_sight")]
    public static BlinkResult Check(EntityId entity, WorldPosition to, BlinkOptions? options = null)
    {
        const string api = "Blink.Check";
        Services.RequireTickThread(api);
        var o = Validate(options, to, api);
        if (entity.IsNone || !World.TryGetPosition(entity, out var at))
            return new BlinkResult(BlinkRefusal.NotKnown, entity, to, null, "the entity has no position");
        return Plan(entity, at, to, o, (f, t, s) => Queries.LineOfSightBetween(f, t, s, o.Realm));
    }

    /// <summary>Blinks <paramref name="entity"/> to <paramref name="to"/>: <see cref="Check"/>, then the game's teleport
    /// (two or three steps later; the task completes on the tick thread). A refused or failed blink does not move it, and
    /// its result says why (<see cref="BlinkResult.Refusal"/>).</summary>
    /// <exception cref="ArgumentException"><paramref name="to"/> is not finite, or the options are out of range.</exception>
    /// <exception cref="KilnUnavailableException">The rays the options need, or the game's teleport, are off.</exception>
    /// <exception cref="InvalidOperationException">Not on the tick thread, or inside a world program's update.</exception>
    /// <example><code>
    /// if (Players.AimPoint(player, 25) is { } aim)
    /// {
    ///     var r = await Blink.To(player, aim.Position, new BlinkOptions { Sight = LineOfSight.Doors, MaxGroundOffset = 2 });
    ///     if (!r.Ok) { /* r.Refusal says why, r.Reason in words: refund, a sound, a message */ }
    /// }
    /// </code></example>
    [TickThreadOnly, RequiresCapability("queries.line_of_sight")]
    public static async Task<BlinkResult> To(EntityId entity, WorldPosition to, BlinkOptions? options = null)
    {
        var plan = Check(entity, to, options);
        if (!plan.Ok || plan.Landing is not { } landing) return plan;
        var o = options ?? BlinkOptions.Default;
        var moved = await Kiln.Teleport.To(entity, landing, new TeleportOptions { FindGround = o.FindGround == GroundSearch.Game });
        return moved.Moved
            ? plan with { Teleport = moved }
            : plan with { Refusal = BlinkRefusal.NotMoved, Reason = $"the game's teleport did not move it: {moved.Reason}", Teleport = moved };
    }

    internal static BlinkOptions Validate(BlinkOptions? options, WorldPosition to, string api)
    {
        var o = options ?? BlinkOptions.Default;
        if (!RayRules.Finite(to)) throw new ArgumentException($"{api}: the destination {to} is not finite", nameof(to));
        if (o.Sight is { } s && !Enum.IsDefined(s)) throw new ArgumentException($"{api}: {(int)s} is no LineOfSight", nameof(options));
        if (!Enum.IsDefined(o.FindGround)) throw new ArgumentException($"{api}: {(int)o.FindGround} is no GroundSearch", nameof(options));
        if (!(o.MaxGroundOffset >= 0 && o.MaxGroundOffset <= MaxGroundOffsetLimit))
            throw new ArgumentException($"{api}: MaxGroundOffset {o.MaxGroundOffset} is not 0 to {MaxGroundOffsetLimit} metres", nameof(options));
        return o;
    }

    /// <summary>The checks, from where the entity stands (<paramref name="at"/>): pure but for <paramref name="sight"/>.</summary>
    internal static BlinkResult Plan(EntityId entity, WorldPosition at, WorldPosition to, BlinkOptions o,
        Func<WorldPosition, WorldPosition, LineOfSight, VoxelSightResult> sight)
    {
        BlinkResult No(BlinkRefusal why, string reason) => new(why, entity, to, null, reason);
        BlinkRefusal Unread(string? reason) => reason == "OutOfGrid" ? BlinkRefusal.OutOfBounds : BlinkRefusal.NotKnown;
        var landing = to;
        if (o.Sight is { } kind)
        {
            var chest = at with { Y = at.Y + Chest };
            var end = to with { Y = to.Y + Lift };
            var length = Distance(chest, end);
            if (length > Queries.MaxRayLength)
                return No(BlinkRefusal.NotKnown, $"{length:0.#} m is further than the way can be checked ({Queries.MaxRayLength} m)");
            if (length >= 0.05)
            {
                var way = sight(chest, end, kind);
                if (!way.Ok) return No(Unread(way.Reason), $"the way there is not known now: {way.Reason}");
                if (!way.Visible)
                {
                    var d = way.BlockedAt ?? way.Obstruction?.Distance ?? 0;
                    var what = way.Door is { } door ? $"a closed door ({door.DisplayName})" : "a wall or the ground";
                    if (!o.StopShort) return No(BlinkRefusal.Blocked, $"{what} is in the way, {d:0.0} m out");
                    var back = Math.Max(0, d - StopShortMetres);
                    if (back < MinMoveMetres) return No(BlinkRefusal.Blocked, $"{what} is in the way, {d:0.0} m out: no room to move");
                    var k = back / length;
                    landing = new WorldPosition(chest.X + (end.X - chest.X) * k, chest.Y + (end.Y - chest.Y) * k - Lift, chest.Z + (end.Z - chest.Z) * k);
                }
            }
        }
        if (o.FindGround == GroundSearch.Below)
        {
            var max = o.MaxGroundOffset;
            var top = landing with { Y = landing.Y + Lift };
            var ground = sight(top, landing with { Y = landing.Y - max }, o.Sight ?? LineOfSight.Voxels);
            if (!ground.Ok) return No(Unread(ground.Reason), $"the ground below is not known now: {ground.Reason}");
            if (ground.Visible) return No(BlinkRefusal.NoGround, $"no ground within {max:0.##} m below");
            landing = landing with { Y = top.Y - (ground.BlockedAt ?? ground.Obstruction?.Distance ?? 0) + AboveGround };
        }
        return new BlinkResult(BlinkRefusal.None, entity, to, landing, null);
    }

    internal static double Distance(WorldPosition a, WorldPosition b)
    {
        double dx = b.X - a.X, dy = b.Y - a.Y, dz = b.Z - a.Z;
        return Math.Sqrt(dx * dx + dy * dy + dz * dz);
    }
}
