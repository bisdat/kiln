// SPDX-License-Identifier: MIT
// The bodies the aim stops at (aim-entities, 0.2.0-dev.32.37): Kiln.Players' AimEntities asks here what an entity's body is.
// A creature or character is an entity with Health and Faction, not dead, and no parent (a weak spot or limb zone is a child
// entity: its creature's own body stands for it); its capsule is its template's MovementColliderConfig (width across, height), times the
// larger of its template's ScaleComponent.uniformScale and its transform's scale. A template Kiln cannot read: the default
// body. Templates are read once each (kiln.gamedata), entities' templates kept a few seconds.
using System.Collections.Concurrent;

namespace Kiln;

internal static class AimBodies
{
    private static readonly ConcurrentDictionary<Guid, AimBody?> Templates = new();
    private static readonly ConcurrentDictionary<uint, (long At, Guid? Template, bool Child)> Entities = new();
    private const long EntityMs = 5000;

    /// <summary>From Kiln.Abilities' startup: the aim reads bodies from here.</summary>
    internal static void Install() => AimEntities.BodyOf = Of;

    /// <summary>The body of <paramref name="e"/>, or null when it is no creature or character. Tick thread.</summary>
    internal static AimBody? Of(EntityId e)
    {
        if (!World.Has(e, "Health") || !World.Has(e, "Faction") || Dead(e)) return null;
        var now = Environment.TickCount64;
        if (!Entities.TryGetValue(e.Value, out var known) || now - known.At > EntityMs)
        {
            EntityInfo? info = null;
            try { info = Spawn.Inspect(e); }
            catch (Exception ex) when (ex is InvalidOperationException or KilnUnavailableException or NotSupportedException) { }
            known = (now, info?.Template, info is { Parent.IsNone: false });
            if (Entities.Count > 4096) Entities.Clear();
            Entities[e.Value] = known;
        }
        if (known.Child) return null;
        // a template is read once kiln.gamedata is up (not cached before: the default body until then)
        var body = known.Template is { } g && Capabilities.Is("kiln.gamedata") ? Templates.GetOrAdd(g, Read) ?? AimEntities.DefaultBody : AimEntities.DefaultBody;
        var scale = World.Transform(e) is { } t ? Math.Max(Math.Max(t.Scale.X, t.Scale.Z), t.Scale.Y) : 1f;
        return Scaled(body, scale);
    }

    /// <summary>Whether the game says <paramref name="e"/> is dead (a corpse is no aim); false when that cannot be read.</summary>
    private static bool Dead(EntityId e)
    {
        try { return Combat.TryGetHealth(e, out var h) && h.Dead; }
        catch (Exception ex) when (ex is InvalidOperationException or KilnUnavailableException) { return false; }
    }

    /// <summary>A body times its transform's scale (a scale that is no positive number: 1). Pure.</summary>
    internal static AimBody Scaled(AimBody body, double scale) =>
        double.IsFinite(scale) && scale > 0 && scale != 1 ? new AimBody(body.Radius * scale, body.Height * scale) : body;

    /// <summary>The body of a template's numbers: MovementColliderConfig width (across) and height, times the template's own
    /// uniform scale; null when they are no positive numbers. Pure.</summary>
    internal static AimBody? FromTemplate(double? width, double? height, double? uniformScale)
    {
        if (width is not { } w || height is not { } h || !double.IsFinite(w) || !double.IsFinite(h) || w <= 0 || h <= 0) return null;
        var s = uniformScale is { } u && double.IsFinite(u) && u > 0 ? u : 1;
        return new AimBody(w / 2 * s, h * s);
    }

    private static AimBody? Read(Guid template)
    {
        try
        {
            if (Content.Templates.Get(template.ToString("D")) is not { } t) return null;
            return FromTemplate(Optional(t, "MovementColliderConfig.width"), Optional(t, "MovementColliderConfig.height"),
                Optional(t, "ScaleComponent.uniformScale"));
        }
        catch (Exception e) when (e is KeyNotFoundException or InvalidOperationException or NotSupportedException or ArgumentException or FormatException or KilnUnavailableException)
        {
            return null;
        }
    }

    private static double? Optional(GameDataEntry t, string path)
    {
        try { return t.GetNumber(path); }
        catch (KeyNotFoundException) { return null; }
    }

    /// <summary>Tests: forget what was read.</summary>
    internal static void Reset()
    {
        Templates.Clear();
        Entities.Clear();
    }
}
