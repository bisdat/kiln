// SPDX-License-Identifier: MIT
// Which game this process runs, for data Kiln ships for one game data build (since 0.2.0-dev.32.37: Kiln.Vfx's catalog of
// the game's VFX parameter layouts). Kiln.Host says the exe's SHA-256 at its start (the core hashed it for KilnBuildInfo);
// Kiln's build record of that exe (kiln/sigdb/builds/<side>/<sha256>.json) says its "svn", the game's data build, which a
// dedicated server and the game client of one game update share.
using System.Text.Json.Nodes;

namespace Kiln;

internal static class RunningGame
{
    private static string? _exe;
    private static Lazy<int?> _dataBuild = new(Read);

    /// <summary>True in a game (Kiln.Host configured it); false in tests and tools, which take shipped data as it is.</summary>
    internal static bool Hosted { get; private set; }

    /// <summary>The game's data build (svn) from Kiln's record of the running exe; null when there is no record of it, or the
    /// record has no svn (an unverified or an old build). Read once, on first use (a small file).</summary>
    internal static int? DataBuild => _dataBuild.Value;

    /// <summary>Kiln.Host, at its start: the running exe's SHA-256 (64 hex digits), or null when the core has none.</summary>
    internal static void Configure(string? exeSha256)
    {
        _exe = exeSha256 is { Length: 64 } s && s.All(char.IsAsciiHexDigit) ? s.ToLowerInvariant() : null;
        _dataBuild = new Lazy<int?>(Read);
        Hosted = true;
    }

    /// <summary>Tests: as Kiln.Host would, with a data build given rather than read (null: none known); <paramref name="hosted"/>
    /// false is back to out of a game.</summary>
    internal static void SetForTests(bool hosted, int? dataBuild)
    {
        _exe = null;
        _dataBuild = new Lazy<int?>(() => dataBuild);
        Hosted = hosted;
    }

    private static int? Read() => _exe is { } sha ? DataBuildOf(Path.Combine(KilnPaths.Root, "sigdb", "builds"), sha) : null;

    /// <summary>The "svn" of the build record <c>&lt;builds&gt;/&lt;side&gt;/&lt;sha256&gt;.json</c> of either side; null when there is none.</summary>
    internal static int? DataBuildOf(string builds, string sha256)
    {
        foreach (var side in new[] { "server", "client" })
        {
            var path = Path.Combine(builds, side, sha256 + ".json");
            try
            {
                if (!File.Exists(path)) continue;
                if (JsonNode.Parse(File.ReadAllText(path)) is JsonObject o && o["svn"] is JsonValue v && v.TryGetValue<int>(out var svn) && svn > 0) return svn;
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or System.Text.Json.JsonException or InvalidOperationException) { }
        }
        return null;
    }
}
