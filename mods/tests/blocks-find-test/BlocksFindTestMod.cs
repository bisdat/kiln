// SPDX-License-Identifier: MIT
// Lab only (0.2.0-dev.32.37, the More Spells report): when a mod's own blocks are there, player-free.
//  - OnLoad: Blocks.Find("recall") of the mod's own blocks/*.json gives the spell's handle (its id and its eternal twin's) before the
//    data pass reached the mod; the status it names, of its dependency blocks-find-base (a data-only mod), compiled first; the
//    mod's other data-file block (the affix "keen") waits for the data pass;
//  - a thread that is not the tick thread (as a game job thread) finds the same handle with the mod id, and a miss there is null;
//  - Content.OnReady: the same handle, and every data-file block of the mod is there before the handler runs;
//  - once the world runs: the game data the handle names (the spell's item and its eternal twin's), and no block error.
// Prints "blocks-find-test: PASS|FAIL|INFO ..." and "blocks-find-test: done" to kiln.log.
using System.Diagnostics;
using Kiln;

namespace BlocksFindTest;

public sealed class BlocksFindTestMod : Mod
{
    private const string Me = "blocks-find-test", Base = "blocks-find-base";
    private int _pass, _fail;
    private SpellHandle? _recall;
    private bool _readyRan;

    private void Info(string s) => Log.Info($"{Me}: INFO {s}");
    private bool Check(bool ok, string what)
    {
        if (ok) _pass++; else _fail++;
        Log.Info($"{Me}: {(ok ? "PASS" : "FAIL")} {what}");
        return ok;
    }

    public override void OnLoad()
    {
        Info($"OnLoad on the tick thread: {Game.IsTickThread}");
        _recall = Blocks.Find("recall") as SpellHandle;
        Check(_recall is { Id: not 0 }, $"OnLoad: Blocks.Find(\"recall\") is the spell of the mod's own blocks/*.json: {_recall?.GameName} 0x{_recall?.Id:x8}");
        Check(_recall?.Eternal is { Id: not 0 }, $"OnLoad: and its eternal twin's item: {_recall?.Eternal?.GameName} 0x{_recall?.Eternal?.Id:x8}");
        Check(Blocks.Find("chill", Base) is BlockHandle<StatusBlock>, $"OnLoad: the dependency's data-file status the spell names compiled first: {Blocks.Find("chill", Base)?.GameName}");
        Info($"OnLoad: the affix keen (not asked) is {(Blocks.Find("keen", Me) == null ? "not compiled yet (the data pass compiles it)" : "there")}");
        var off = Task.Run(() => (Game.IsTickThread, Blocks.Find("recall", Me), Blocks.Find("no-such-block", Me))).GetAwaiter().GetResult();
        Check(!off.Item1 && ReferenceEquals(off.Item2, _recall), "another thread (not the tick thread) finds the same handle with the mod id");
        Check(off.Item3 == null, "and a name the mod lacks is null there (no throw)");
        Content.OnReady(e =>
        {
            _readyRan = true;
            Check(ReferenceEquals(Blocks.Find("recall"), _recall), $"Content.OnReady (generation {e.Generation}, reload {e.Reload}): the same handle");
            Check(Blocks.Find("keen") != null, "Content.OnReady: every data-file block of the mod is there before the handler (the affix keen)");
            Check(Blocks.Find("chill", Base) != null, "Content.OnReady: and the dependency's");
            var job = Task.Run(() => Blocks.Find("keen", Me)).GetAwaiter().GetResult();
            Check(job != null, "Content.OnReady: another thread finds the affix too");
        });
        _ = Run();
    }

    private async Task Steps(int n)
    {
        for (var i = 0; i < n; i++) await Context.Scheduler.NextTick();
    }

    private async Task Run()
    {
        try
        {
            var sw = Stopwatch.StartNew();
            while (!Spawn.WorldRunning && sw.Elapsed.TotalSeconds < 300) await Steps(1);
            await Steps(100);
            Check(_readyRan, "Content.OnReady ran");
            if (_recall != null)
            {
                Check(Content.ItemData.Get(_recall.GameName) != null, $"the world runs: the spell's item is game data ({_recall.GameName})");
                Check(_recall.Eternal is { } t && Content.ItemData.Get(t.GameName) != null, $"and its eternal twin's ({_recall.Eternal?.GameName})");
            }
            foreach (var mod in new[] { Me, Base })
            {
                var report = Blocks.Report().TryGetValue(mod, out var r) ? r : default;
                Check(report.Blocks is { Count: > 0 } && report.Errors is { Count: 0 },
                    $"{mod}: blocks [{string.Join(", ", report.Blocks ?? [])}], errors [{string.Join(" | ", report.Errors ?? [])}]");
            }
        }
        catch (Exception e) { Check(false, "threw: " + e); }
        finally { Log.Info($"{Me}: done pass={_pass} fail={_fail}"); }
    }
}
