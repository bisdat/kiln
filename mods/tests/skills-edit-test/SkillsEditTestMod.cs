// SPDX-License-Identifier: MIT
// kiln#236 lab test: edits of the game's own skill-tree nodes and a mod section, checked through the game's own functions on a
// dedicated (lab) server: its NodeById and id list (GameTree.Dump), the round trip of the served resource, and its Reachable,
// SkillUiRebuild, TreeConnected and LevelsValid on scratch lists (GameTree.Simulate), with the login guard's repair between.
// kiln.log: "skills-edit-test: PASS/FAIL ...", then "skills-edit-test done: N PASS, M FAIL".
using System.Diagnostics;
using System.Text.Json.Nodes;
using Kiln;

namespace SkillsEditTest;

public sealed class SkillsEditTestMod : Mod
{
    private int _pass, _fail;
    private const uint Moved = 0x81d8b64f, NewAnchor = 0xd9c5f716, Hidden = 0xbb3cba58, OldRoot = 0x52125458, After = 0xab7d6537,
        Attr = 0xcfa5985b;

    public override void OnLoad()
    {
        if (!Client.IsDedicatedServer)
        {
            Log.Info("skills-edit-test: the suite runs on a dedicated (lab) server");
            return;
        }
        _ = Run();
    }

    private async Task Run()
    {
        try
        {
            var sw = Stopwatch.StartNew();
            while (!Spawn.WorldRunning && sw.Elapsed.TotalSeconds < 240) await Context.Scheduler.NextTick();
            for (var i = 0; i < 40; i++) await Context.Scheduler.NextTick();
            TestEdits();
            TestSimulate();
        }
        catch (Exception e)
        {
            Fail($"exception: {e}");
        }
        Log.Info($"skills-edit-test done: {_pass} PASS, {_fail} FAIL");
    }

    private static JsonObject? Node(JsonArray nodes, uint id) =>
        nodes.OfType<JsonObject>().FirstOrDefault(n => (string?)n["id"] == $"0x{id:x8}");

    private void TestEdits()
    {
        var edits = GameTree.Edits.Where(e => e.Owner == "skills-edit-test").ToList();
        foreach (var e in edits) Log.Info($"skills-edit-test: edit 0x{e.Node:x8} ({e.DisplayName}) {e.State} {e.Error} {string.Join("; ", e.Notes)}");
        Check(edits.Count == 3 && edits.All(e => e.State == "in-tree" && e.Error is null), $"the three edits are in the tree ({edits.Count})");
        var st = GameTree.Status!;
        Log.Info($"skills-edit-test: {st}");
        var dump = JsonNode.Parse(GameTree.Dump())!;
        var nodes = dump["nodes"]!.AsArray();
        Check(nodes.Count == st.Nodes && nodes.All(n => n?["missing"] is null), $"the game's id list and NodeById agree with the served tree ({nodes.Count} nodes, {dump["maps"]?.ToJsonString()})");
        Check(Node(nodes, Hidden) is null, "0xbb3cba58 is not in the game's tree (hidden)");
        var m = Node(nodes, Moved);
        Log.Info($"skills-edit-test: 0x81d8b64f in the game's tree: {m?.ToJsonString()}");
        Check(m is not null && (int)m["cost"]! == 2 && (int)m["maxLevel"]! == 3 && (int)m["levelIndex"]! > 90 &&
              Math.Abs((double)m["x"]! - 3047) < 0.5 && Math.Abs((double)m["y"]! - 4256) < 0.5 && (int)m["in"]! + (int)m["out"]! == 1,
            "the game's NodeById reads 0x81d8b64f at (3047, 4256), cost 2, 3 levels in a free level slot, one link");
        var a = Node(nodes, Attr);
        Check(a is not null && (string?)a["program"] == "937e39f4-4863-490c-96a4-b7b9b385d0ed", "0xcfa5985b keeps the attribute program");
        var defs = GameTree.Definitions.Where(d => d.Name.StartsWith("skilledit_", StringComparison.Ordinal)).ToList();
        Check(defs.Count == 2 && defs.All(d => d.State == "in-tree" && GameTree.ShadowNodes.Contains(d.Id)),
            $"the mod section is two shadow nodes ({string.Join(", ", defs.Select(d => $"{d.Name} {d.State} index {d.Index}"))})");
        var expanded = GameTree.Resource(0, out var check);
        var c = JsonNode.Parse(check)!;
        Check(c["ok"]!.GetValue<bool>() && c["served"]!.GetValue<bool>() && (int)c["hidden"]! == 1,
            $"round trip of the served resource ({expanded.Length} bytes) with the edits: {check}");
    }

    private void TestSimulate()
    {
        var start = GameTree.Definitions.First(d => d.Name == "skilledit_start").Id;
        var edge = GameTree.Definitions.First(d => d.Name == "skilledit_edge").Id;
        // a save from before the edits: the root 0x52125458's branch, 0x81d8b64f then 0xab7d6537, and the hidden 0xbb3cba58
        var r = GameTree.Simulate(
            (GameTreeSimOp.Unlock, Moved),          // 0: no longer next to a root
            (GameTreeSimOp.UnlockForce, Moved),     // 1: as the save has it
            (GameTreeSimOp.UnlockForce, After),     // 2
            (GameTreeSimOp.AddRaw, Hidden),         // 3: a node the tree no longer has
            (GameTreeSimOp.Check, 0),               // 4: the game's own verdict
            (GameTreeSimOp.Strip, 0),               // 5: the login guard's strip of unknown ids
            (GameTreeSimOp.Check, 0),               // 6
            (GameTreeSimOp.Repair, 0),              // 7: the login guard's repair
            (GameTreeSimOp.Check, 0),               // 8
            (GameTreeSimOp.Check, start),           // 9: the section's entry node, nothing unlocked
            (GameTreeSimOp.Check, edge),            // 10
            (GameTreeSimOp.Check, OldRoot));        // 11
        foreach (var x in r) Log.Info($"skills-edit-test: {x}");
        Check(!r[0].Reachable && !r[0].Ok, "the game's Reachable: 0x81d8b64f is no longer next to the root it hung on");
        Check(!r[3].Known && !r[4].Rebuild, "a save with the hidden node: the game's SkillUiRebuild fails (it would reset the whole tree)");
        Check(r[5].Stripped == 1 && r[6].Rebuild && !r[6].Connected,
            "after the strip the game's check still fails: 0x81d8b64f and 0xab7d6537 are not linked to a root any more");
        Check(r[7].Ok && r[7].Stripped == 2 && r[8].Rebuild && r[8].Connected && r[8].LevelsValid && r[8].UnlockedNodes == 0,
            $"after Kiln's repair the game's own join check passes (rebuild, connected, levels; {r[8].UnlockedNodes} nodes left)");
        Check(r[9].Reachable, "the game's Reachable answers yes for the section's entry node with nothing unlocked");
        Check(!r[10].Reachable, "and no for the node behind it");
        // the new link: with 0xd9c5f716's branch taken, 0x81d8b64f is reachable through it
        var path = PathTo(NewAnchor);
        var steps = path.Select(id => (GameTreeSimOp.UnlockForce, id)).Append((GameTreeSimOp.UnlockForce, NewAnchor))
            .Append((GameTreeSimOp.Unlock, Moved)).Append((GameTreeSimOp.Unlock, Moved)).Append((GameTreeSimOp.Repair, 0u)).ToArray();
        var r2 = GameTree.Simulate(steps);
        var unlock = r2[^3];
        var second = r2[^2];
        var repair = r2[^1];
        Log.Info($"skills-edit-test: path to 0xd9c5f716: {string.Join(" ", path.Select(p => $"0x{p:x8}"))}; {unlock}; {second}; {repair}");
        Check(unlock.Reachable && unlock.Ok && unlock.Connected && second.Ok && second.Level == 2 && second.LevelsValid,
            "the game's own unlock takes 0x81d8b64f through its new link with 0xd9c5f716, and a second level (it has 3 now)");
        Check(repair.Ok && repair.Stripped == 0 && repair.Connected, "the repair leaves a valid tree alone");
    }

    // root 0xe2ba2f53 -> 0x07fdab40 -> 0x994d15dc -> 0xd9c5f716 on the game's tree (the shortest path from a root that neither the
    // hidden 0xbb3cba58 nor the edited 0x81d8b64f is on; read offline from the client's resource, tools/kfc)
    private static List<uint> PathTo(uint target) => target == NewAnchor ? [0x07fdab40, 0x994d15dc] : [];

    private void Check(bool ok, string what)
    {
        if (ok) Pass(what);
        else Fail(what);
    }

    private void Pass(string s) { _pass++; Log.Info($"skills-edit-test: PASS {s}"); }
    private void Fail(string s) { _fail++; Log.Warn($"skills-edit-test: FAIL {s}"); }
}
