// SPDX-License-Identifier: MIT
using System.Numerics;
using Xunit;

namespace Kiln.PlayerTests;

/// <summary>Players.AimPoint without a game (0.2.0-dev.32.37): where the view ray starts (where it passes the chest, never
/// behind the camera), the range rule, and an AimTarget's heading. The rays and the read are the lab's
/// (mods/tests/aim-effects-test).</summary>
public sealed class PlayerAimPointTests
{
    private static PlayerAim Aim(WorldPosition origin, Vector3 direction) =>
        new(origin, Vector3.Normalize(direction), Quaternion.Identity, 3.5f, 1.1f, PlayerStateOrigin.Server);

    [Fact]
    public void The_ray_starts_where_it_passes_the_chest_not_at_the_camera()
    {
        // camera 4 m behind and 1 m above a chest at (0, 11.5, 0), looking along +Z, slightly down
        var aim = Aim(new WorldPosition(0, 12.5, -4), new Vector3(0, -0.25f, 1));
        var start = AimMath.RayStart(aim, new WorldPosition(0, 11.5, 0));
        // the point of the ray nearest to the chest: the projection along the direction
        var d = Vector3.Normalize(new Vector3(0, -0.25f, 1));
        var t = (0 - 0) * d.X + (11.5 - 12.5) * d.Y + (0 - -4) * d.Z;
        Assert.Equal(-4 + d.Z * t, start.Z, 6);
        Assert.Equal(12.5 + d.Y * t, start.Y, 6);
        Assert.True(start.Z > -0.5 && start.Z < 0.5);
    }

    [Fact]
    public void A_chest_behind_the_camera_starts_the_ray_at_the_camera()
    {
        var aim = Aim(new WorldPosition(5, 5, 5), new Vector3(1, 0, 0));
        var start = AimMath.RayStart(aim, new WorldPosition(0, 5, 5));
        Assert.Equal(new WorldPosition(5, 5, 5), start);
        Assert.Equal(new WorldPosition(15, 5, 5), AimMath.Along(start, aim.Direction, 10));
        Assert.Equal(10, AimMath.Distance(start, AimMath.Along(start, aim.Direction, 10)), 9);
    }

    [Theory]
    [InlineData(0)]
    [InlineData(-1)]
    [InlineData(200.5)]
    [InlineData(double.NaN)]
    public void A_range_out_of_bounds_throws_before_anything_is_read(double range)
    {
        Assert.Throws<ArgumentOutOfRangeException>(() => Players.AimPoint(new EntityId(1), range));
    }

    [Fact]
    public void A_target_faces_from_the_player_to_the_point()
    {
        var aim = Aim(new WorldPosition(0, 0, 0), new Vector3(0, 0, 1));
        var from = new WorldPosition(0, 0, 0);
        Assert.Equal(90f, new AimTarget(new WorldPosition(10, 0, 0), AimTargetKind.Surface, 10, aim, from).YawDegrees, 3);
        Assert.Equal(180f, new AimTarget(new WorldPosition(0, -2, -10), AimTargetKind.Ground, 10, aim, from).YawDegrees, 3);
        // straight below: the camera's heading
        Assert.Equal(aim.YawDegrees, new AimTarget(new WorldPosition(0, -5, 0), AimTargetKind.Ground, 5, aim, from).YawDegrees, 3);
        Assert.True(new AimTarget(from, AimTargetKind.Surface, 0, aim, from).OnGround);
        Assert.False(new AimTarget(from, AimTargetKind.Air, 0, aim, from).OnGround);
        // never-null DisplayName (0.2.0-dev.32.37 review)
        Assert.Equal("Surface, 12.1 m away", new AimTarget(from, AimTargetKind.Surface, 12.06, aim, from).DisplayName);
        Assert.Equal("Air, 50.0 m away", new AimTarget(from, AimTargetKind.Air, 50, aim, from).DisplayName);
        Assert.Equal("Aim point, 1.0 m away", new AimTarget(from, (AimTargetKind)9, 1, aim, from).DisplayName);
    }

    [Fact]
    public void A_respawn_point_is_the_spawn_point_of_its_scene_id_else_the_nearest_start_location()
    {
        var points = new List<(uint Scene, RespawnKind Kind, EntityId Entity, WorldPosition At)>
        {
            (0x11, RespawnKind.StartLocation, new EntityId(100), new WorldPosition(0, 0, 0)),
            (0x12, RespawnKind.StartLocation, new EntityId(101), new WorldPosition(1000, 0, 0)),
            (0x77, RespawnKind.Base, new EntityId(200), new WorldPosition(50, 10, 50)),
        };
        var altar = Players.PickRespawn(0x77, null, points)!;
        Assert.Equal((RespawnKind.Base, 0x77u, new EntityId(200), "Base", false), (altar.Kind, altar.SceneId, altar.SpawnPoint, altar.DisplayName, altar.IsDefault));
        var start = Players.PickRespawn(0, new WorldPosition(990, 0, 0), points)!;
        Assert.Equal((new EntityId(101), true, "Start location"), (start.SpawnPoint, start.IsDefault, start.DisplayName));
        Assert.Equal(new EntityId(100), Players.PickRespawn(0, null, points)!.SpawnPoint);
        Assert.Null(Players.PickRespawn(0x99, null, points));  // not seen
        Assert.Null(Players.PickRespawn(0, null, points.Where(p => p.Kind != RespawnKind.StartLocation).ToList()));
        Assert.All(Enum.GetValues<RespawnKind>(), k => Assert.False(string.IsNullOrEmpty(new RespawnPoint(k, 1, default, default).DisplayName)));
    }
}
