// SPDX-License-Identifier: MIT
// Server-locked mod settings (docs/kiln/server-locked-settings.md): the rules' decision for one entry, the authors' hints,
// what a server sends (registered configs and snapshot-only ones), and the client side: the server's values run in a
// config of any kind, read-only, never reach the player's file, and the player's own come back on leave or after a crash.
using System.Text.Json;
using System.Text.Json.Nodes;
using Xunit;

namespace Kiln.Api.Tests;

/// <summary>A client config like Kiln Auto Loot's personal settings.</summary>
public sealed class LockClientConfig
{
    [Range(1, 50)]
    public float Radius { get; set; } = 15f;

    public bool Looting { get; set; } = true;

    [Personal("only changes what you see")]
    public bool ShowRays { get; set; }

    public LockLooks Looks { get; set; } = new();
}

[Personal]
public sealed class LockLooks
{
    public string Colour { get; set; } = "gold";

    [Personal("your eyes")]
    public int Size { get; set; } = 3;
}

[Personal("all of it is yours")]
public sealed class LockPersonalClass
{
    public int A { get; set; } = 1;
}

public sealed class ConfigLocksTests : KilnTest
{
    private static LockRules R(bool all, string locks, string unlocks) =>
        new(all, locks.Split('|', StringSplitOptions.RemoveEmptyEntries), unlocks.Split('|', StringSplitOptions.RemoveEmptyEntries));

    private string Dir => Path.Combine(Root, "config");

    // The table the launcher's configLocks.ts decide() is tested with too (launcher/unit-tests or launcher/unit).
    [Theory]
    [InlineData(false, "", "", "m", "c", "p", false, false, "none")]
    [InlineData(false, "", "", "m", "c", "p", true, true, "synced")]
    [InlineData(true, "", "", "m", "c", "p", false, true, "lockAll")]
    [InlineData(true, "", "", "kiln", "kiln-ui", "scale", false, false, "none")]
    [InlineData(true, "sync", "", "kiln", "sync", "acceptConfigs", true, false, "never")]
    [InlineData(true, "", "", "m", "locked-settings", "lockAll", false, false, "never")]
    [InlineData(true, "", "", "m", "SYNC", "x", false, false, "never")]
    [InlineData(true, "", "mod:m", "m", "c", "p", true, false, "mod")]
    [InlineData(false, "c", "mod:m", "m", "c", "p", false, true, "config")]
    [InlineData(false, "c", "c:p", "m", "c", "p", false, false, "entry")]
    [InlineData(false, "c:pvp", "", "m", "c", "pvp.damageFactor", false, true, "entry")]
    [InlineData(false, "c:pvp", "c:pvp.damageFactor", "m", "c", "pvp.damageFactor", false, false, "entry")]
    [InlineData(false, "c:pvp", "c:pvp.damageFactor", "m", "c", "pvp.enabled", false, true, "entry")]
    [InlineData(false, "c:pv", "", "m", "c", "pvp.enabled", false, false, "none")]
    [InlineData(false, "c", "c", "m", "c", "p", false, false, "config")]
    [InlineData(false, "C:PVP", "", "M", "c", "pvp.Enabled", false, true, "entry")]
    [InlineData(false, "mod:M", "", "m", "c", "p", false, true, "mod")]
    [InlineData(false, "", "c:p", "m", "c", "p", true, false, "entry")]
    [InlineData(false, "mod:kiln", "", "kiln", "kiln-ui", "scale", false, false, "none")]
    [InlineData(false, "kiln-ui", "", "kiln", "kiln-ui", "scale", false, true, "config")]
    [InlineData(false, " c ", "", "m", "c", "p", false, true, "config")]
    [InlineData(false, "c:", "", "m", "c", "p", false, false, "none")]
    [InlineData(false, "other", "", "m", "c", "p", true, true, "synced")]
    public void Decide_takes_the_most_specific_rule(bool all, string locks, string unlocks, string mod, string config, string path,
        bool synced, bool locked, string by)
    {
        var (l, b) = ConfigLocks.Decide(R(all, locks, unlocks), mod, config, path, synced);
        Assert.Equal(locked, l);
        Assert.Equal(by, ConfigLocks.Name(b));
    }

    [Fact]
    public void Personal_hints_reach_the_entries_the_live_schema_and_the_snapshot()
    {
        var cfg = As(NewMod("m"), () => Config.Register<LockClientConfig>(ConfigKind.Client));
        var e = cfg.Entries.ToDictionary(x => x.Path);
        Assert.Null(e["radius"].Personal);
        Assert.Equal("only changes what you see", e["showRays"].Personal);
        Assert.Equal("", e["looks.colour"].Personal);       // [Personal] on the section's class, no reason
        Assert.Equal("your eyes", e["looks.size"].Personal); // the entry's own reason wins
        var live = cfg.Schema();
        Assert.Equal("only changes what you see", live["entries"]!.AsArray().First(x => (string?)x!["path"] == "showRays")!["personal"]!.GetValue<string>());
        Assert.False(live["entries"]!.AsArray().First(x => (string?)x!["path"] == "radius")!.AsObject().ContainsKey("personal"));
        Assert.Equal("", live["sections"]!.AsArray().Single()!["personal"]!.GetValue<string>());
        var snap = JsonNode.Parse(File.ReadAllText(cfg.SnapshotPath))!;
        Assert.Equal("your eyes", snap["entries"]!.AsArray().First(x => (string?)x!["path"] == "looks.size")!["personal"]!.GetValue<string>());

        var whole = As(NewMod("p"), () => Config.Register<LockPersonalClass>(ConfigKind.Client));
        Assert.Equal("all of it is yours", whole.Entries.Single().Personal);
    }

    [Fact]
    public void Hints_never_stop_a_lock()
    {
        var cfg = As(NewMod("m"), () => Config.Register<LockClientConfig>(ConfigKind.Client));
        var items = ConfigLocks.Build(R(true, "", ""), [cfg], []);
        var values = JsonNode.Parse(items.Single().Values)!;
        Assert.NotNull(values["showRays"]);
        Assert.NotNull(values["looks"]!["size"]);
        Assert.Equal(5, items.Single().Entries);
    }

    [Fact]
    public void Without_rules_only_the_authors_synced_entries_of_server_and_common_configs_go_out()
    {
        var common = As(NewMod("a"), () => Config.Register<TestConfig>(ConfigKind.Common));
        var client = As(NewMod("m"), () => Config.Register<LockClientConfig>(ConfigKind.Client));
        var items = ConfigLocks.Build(LockRules.None, [common, client], []);
        var item = Assert.Single(items);
        Assert.Equal("a", item.Id);
        Assert.Equal(JsonNode.Parse(common.SyncedValuesJson())!.ToJsonString(), JsonNode.Parse(item.Values)!.ToJsonString());
    }

    [Fact]
    public void Lock_all_takes_every_entry_of_every_mod_and_unlock_makes_exceptions()
    {
        var common = As(NewMod("a"), () => Config.Register<TestConfig>(ConfigKind.Common));
        var client = As(NewMod("m"), () => Config.Register<LockClientConfig>(ConfigKind.Client));
        Assert.NotNull(ConfigLocks.File);  // Kiln's own lock file is registered too; never sent
        var all = ConfigLocks.Build(R(true, "", ""), Config.All, []);
        Assert.Equal(["a", "m-client"], all.Select(i => i.Id).Order());
        Assert.Equal(common.Entries.Count, all.First(i => i.Id == "a").Entries);

        var some = ConfigLocks.Build(R(true, "", "mod:a|m-client:looks"), Config.All, []);
        var m = Assert.Single(some);
        Assert.Equal("m-client", m.Id);
        var values = JsonNode.Parse(m.Values)!.AsObject();
        Assert.False(values.ContainsKey("looks"));
        Assert.Equal(15, values["radius"]!.GetValue<double>());

        // unlock overrides the author's [Synced] too
        var unsynced = ConfigLocks.Build(R(false, "", "a:pvp.damageFactor"), [common], []);
        Assert.Empty(unsynced);
    }

    private void Snapshot(string id, string mod, string kind, string entries)
    {
        Directory.CreateDirectory(Path.Combine(Dir, ".schema"));
        File.WriteAllText(Path.Combine(Dir, ".schema", id + ".json"),
            $$"""{"format":1,"source":"kiln","file":"{{id}}.json","valueFormat":"jsonc","id":"{{id}}","mod":"{{mod}}","kind":"{{kind}}","sections":[],"entries":[{{entries}}]}""");
    }

    private const string OtherEntries =
        """{"path":"speed","type":"int","default":3,"synced":false},{"path":"mode","type":"enum","default":"Slow","options":["Slow","Fast"],"personal":"yours"}""";

    [Fact]
    public void A_config_only_clients_register_is_sent_from_its_snapshot_and_the_servers_file()
    {
        Snapshot("other-client", "other", "client", OtherEntries);
        File.WriteAllText(Path.Combine(Dir, "other-client.json"), "{\n  // the server's own\n  \"speed\": 9,\n}\n");
        var offline = ConfigLocks.ReadOffline(Dir);
        var o = Assert.Single(offline);
        Assert.True(o.HasFile);
        Assert.Null(o.Error);
        Assert.Equal("yours", o.Entries.First(e => e.Path == "mode").Personal);
        var item = Assert.Single(ConfigLocks.Build(R(false, "mod:other", ""), [], offline));
        Assert.Equal(ConfigKind.Client, item.Kind);
        var v = JsonNode.Parse(item.Values)!;
        Assert.Equal(9, v["speed"]!.GetValue<int>());
        Assert.Equal("Slow", v["mode"]!.GetValue<string>());   // not in the file: the snapshot's default

        File.Delete(Path.Combine(Dir, "other-client.json"));
        var defaults = Assert.Single(ConfigLocks.ReadOffline(Dir));
        Assert.False(defaults.HasFile);
        Assert.Equal(3, JsonNode.Parse(ConfigLocks.Build(R(true, "", ""), [], [defaults]).Single().Values)!["speed"]!.GetValue<int>());

        File.WriteAllText(Path.Combine(Dir, "other-client.json"), "{ not json");
        var broken = Assert.Single(ConfigLocks.ReadOffline(Dir));
        Assert.NotNull(broken.Error);
        Assert.Empty(ConfigLocks.Build(R(true, "", ""), [], [broken]));  // never the defaults over a file that could not be read
    }

    [Fact]
    public void A_registered_config_wins_over_its_snapshot()
    {
        var client = As(NewMod("m"), () => Config.Register<LockClientConfig>(ConfigKind.Client));
        Assert.True(File.Exists(client.SnapshotPath));
        var offline = ConfigLocks.ReadOffline(Dir);
        Assert.Contains(offline, o => o.Id == "m-client");
        var item = Assert.Single(ConfigLocks.Build(R(true, "", ""), [client], offline));
        Assert.Equal(5, item.Entries);
    }

    [Fact]
    public void The_off_tick_look_reads_the_snapshots_again_only_after_a_change()
    {
        Snapshot("other-client", "other", "client", OtherEntries);
        var v0 = ConfigLocks.OfflineVersion;
        ConfigLocks.LookAt(Dir);
        ConfigLocks.LookAt(Dir);
        Assert.Equal(v0 + 1, ConfigLocks.OfflineVersion);
        Assert.Single(ConfigLocks.Offline);
        File.WriteAllText(Path.Combine(Dir, "other-client.json"), "{\"speed\": 12}");
        ConfigLocks.LookAt(Dir);
        Assert.Equal(v0 + 2, ConfigLocks.OfflineVersion);
        Assert.True(ConfigLocks.Offline.Single().HasFile);
    }

    [Fact]
    public void Locked_values_run_in_a_client_config_read_only_and_never_reach_the_players_file()
    {
        var cfg = As(NewMod("m"), () => Config.Register<LockClientConfig>(ConfigKind.Client));
        Assert.True(cfg.TrySet("radius", 22, out _));
        var fileBefore = File.ReadAllText(cfg.FilePath);

        using (var notLocked = JsonDocument.Parse("""{"radius": 30, "looting": false}"""))
        {
            var (c0, _, _) = cfg.ApplyServerValues(notLocked.RootElement);  // STATE: [Synced] entries only
            Assert.Empty(c0);
            Assert.Equal(22f, cfg.Value.Radius);
        }

        using var locked = JsonDocument.Parse("""{"radius": 30, "looting": false}""");
        var (changed, _, errors) = cfg.ApplyServerValues(locked.RootElement, all: true);
        Assert.Empty(errors);
        Assert.Equal(["looting", "radius"], changed.Order());
        Assert.Equal(30f, cfg.Value.Radius);
        Assert.False(cfg.Value.Looting);
        Assert.True(cfg.IsFromServer("radius"));
        Assert.False(cfg.IsFromServer("showRays"));
        Assert.False(cfg.TrySet("radius", 10, out var why));
        Assert.Contains("server", why);
        var entry = cfg.Entries.First(e => e.Path == "radius");
        Assert.True(entry.FromServer);
        Assert.Equal(22f, entry.FileValue);
        cfg.Save();  // a mod saving its Value in code keeps the player's own values in the file
        Assert.Equal(fileBefore, File.ReadAllText(cfg.FilePath));
        Assert.True(cfg.TrySet("showRays", true, out _));  // unlocked entries stay the player's
        Assert.Equal(22f, JsonNode.Parse(File.ReadAllText(cfg.FilePath), documentOptions: new JsonDocumentOptions { CommentHandling = JsonCommentHandling.Skip, AllowTrailingCommas = true })!["radius"]!.GetValue<float>());

        var back = cfg.ClearServerValues();
        Assert.Equal(["looting", "radius"], back.Order());
        Assert.Equal(22f, cfg.Value.Radius);
        Assert.True(cfg.Value.Looting);
        Assert.Empty(cfg.ServerValues);
    }

    [Fact]
    public void After_a_crash_the_next_start_reads_the_players_own_values()
    {
        var mod = NewMod("m");
        var cfg = As(mod, () => Config.Register<LockClientConfig>(ConfigKind.Client));
        Assert.True(cfg.TrySet("radius", 22, out _));
        using (var locked = JsonDocument.Parse("""{"radius": 44, "looting": false}"""))
            cfg.ApplyServerValues(locked.RootElement, all: true);
        Assert.Equal(44f, cfg.Value.Radius);

        Config.Reset();  // the game died while connected: no leave, nothing restored in memory
        var again = As(NewMod("m"), () => Config.Register<LockClientConfig>(ConfigKind.Client));
        Assert.Equal(22f, again.Value.Radius);
        Assert.True(again.Value.Looting);
        Assert.Empty(again.ServerValues);
    }

    [Fact]
    public void A_file_edited_or_deleted_while_connected_keeps_the_players_own_values()
    {
        var cfg = As(NewMod("m"), () => Config.Register<LockClientConfig>(ConfigKind.Client));
        Assert.True(cfg.TrySet("radius", 22, out _));
        using (var locked = JsonDocument.Parse("""{"radius": 44}"""))
            cfg.ApplyServerValues(locked.RootElement, all: true);

        // the player edits their own file while connected: the server's value keeps running, theirs is kept for later
        File.WriteAllText(cfg.FilePath, File.ReadAllText(cfg.FilePath).Replace("22", "25"));
        cfg.Reload();
        Assert.Equal(44f, cfg.Value.Radius);
        Assert.Equal(25f, cfg.Entries.First(e => e.Path == "radius").FileValue);

        // the file disappears while connected: written again with the player's own value, never the server's
        File.Delete(cfg.FilePath);
        cfg.Reload();
        Assert.True(File.Exists(cfg.FilePath));
        Assert.DoesNotContain("44", File.ReadAllText(cfg.FilePath));
        Assert.Contains("25", File.ReadAllText(cfg.FilePath));
        Assert.Equal(44f, cfg.Value.Radius);

        cfg.ClearServerValues();
        Assert.Equal(25f, cfg.Value.Radius);
    }

    [Fact]
    public void Values_another_mod_version_refuses_keep_the_players_own_and_unknown_entries_are_ignored()
    {
        var cfg = As(NewMod("m"), () => Config.Register<LockClientConfig>(ConfigKind.Client));
        using var doc = JsonDocument.Parse("""{"radius": "lots", "looting": 3, "removedLater": 1, "looks": {"size": 99}}""");
        var (changed, _, errors) = cfg.ApplyServerValues(doc.RootElement, all: true);
        Assert.Equal(["looks.size"], changed);
        Assert.Equal(2, errors.Count);
        Assert.Contains(errors, e => e.StartsWith("radius"));
        Assert.Contains(errors, e => e.StartsWith("looting"));
        Assert.Equal(15f, cfg.Value.Radius);
        Assert.Equal(["looks.size"], cfg.ServerValues);
    }

    [Fact]
    public void A_mod_loaded_while_connected_gets_the_locked_values_before_Register_returns()
    {
        using var doc = JsonDocument.Parse("""{"radius": 40}""");
        var values = doc.RootElement.Clone();
        Config.ServerValuesFor = f => f.Id == "m-client" ? (values, true) : null;
        try
        {
            var cfg = As(NewMod("m"), () => Config.Register<LockClientConfig>(ConfigKind.Client));
            Assert.Equal(40f, cfg.Value.Radius);
            Assert.True(cfg.IsFromServer("radius"));
            Assert.Contains("15", File.ReadAllText(cfg.FilePath).Split('\n').Single(l => l.Contains("\"radius\"")));  // the file keeps the player's
        }
        finally
        {
            Config.ServerValuesFor = null;
        }
    }

    [Fact]
    public void The_lock_file_is_kilns_own_config_and_the_admin_view_shows_rules_hints_and_decisions()
    {
        var client = As(NewMod("m"), () => Config.Register<LockClientConfig>(ConfigKind.Client));
        Snapshot("other-client", "other", "client", OtherEntries);
        ConfigLocks.LookAt(Dir);
        var file = ConfigLocks.File!;
        Assert.Equal("kiln", file.ModId);
        Assert.Equal(Path.Combine(Dir, "locked-settings.json"), file.FilePath);
        Assert.True(file.TrySet("lockAll", true, out _));
        Assert.True(file.TrySet("unlock", new List<string> { "m-client:showRays" }, out _));

        var view = ConfigLocks.View();
        Assert.True(view["lockAll"]!.GetValue<bool>());
        Assert.Equal("locked-settings", view["config"]!.GetValue<string>());
        var configs = view["configs"]!.AsArray().Select(c => c!.AsObject()).ToList();
        Assert.DoesNotContain(configs, c => (string?)c["id"] == "locked-settings");
        var m = configs.Single(c => (string?)c["id"] == "m-client");
        Assert.Equal("running", m["source"]!.GetValue<string>());
        Assert.Equal("client", m["kind"]!.GetValue<string>());
        var rays = m["entries"]!.AsArray().Single(e => (string?)e!["path"] == "showRays")!;
        Assert.False(rays["locked"]!.GetValue<bool>());
        Assert.Equal("entry", rays["by"]!.GetValue<string>());
        Assert.Equal("only changes what you see", rays["personal"]!.GetValue<string>());
        var radius = m["entries"]!.AsArray().Single(e => (string?)e!["path"] == "radius")!;
        Assert.Equal("lockAll", radius["by"]!.GetValue<string>());
        var other = configs.Single(c => (string?)c["id"] == "other-client");
        Assert.Equal("defaults", other["source"]!.GetValue<string>());
        Assert.True(other["entries"]!.AsArray().All(e => e!["locked"]!.GetValue<bool>()));
        Assert.Equal(["m-client", "other-client"], configs.Select(c => (string)c["id"]!).Where(id => id != "locked-settings"));
        _ = client;
    }
}
