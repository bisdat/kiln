// SPDX-License-Identifier: MIT
using Xunit;

namespace Kiln.Api.Tests;

public sealed class ChatDiagnosticsTests : KilnTest
{
    private readonly ServerPhase _previousPhase = Lifecycle.Phase;

    public override void Dispose()
    {
        Lifecycle.Phase = _previousPhase;
        base.Dispose();
    }

    private static bool Typed(string text) => Chat.Dispatch(new ChatMessage(1, null, 0x41, text, Commands.IsCommandLine(text)));

    [Fact]
    public void World_start_logs_one_info_summary_with_total_and_double_slash_counts()
    {
        var mod = NewMod("diag-cmd");
        As(mod, () =>
        {
            Commands.Register("alpha", _ => { });
            Commands.Register("beta", _ => { }, aliases: ["/b"]);
            Commands.Register("/wand", _ => { });
            Commands.Register("/undo", _ => { });
        });

        var expectedTotal = Commands.List().Count;
        Lifecycle.Phase = ServerPhase.Booting;
        Lifecycle.Phase = ServerPhase.Running;
        Events.Post(new ServerStartedEvent(1, "first-step"));
        // A duplicate ServerStartedEvent in the same session must not emit a second summary.
        Events.Post(new ServerStartedEvent(2, "duplicate"));

        var summaries = Backend.Lines
            .Where(l => l.StartsWith("Info: kiln.chat:", StringComparison.Ordinal) && l.Contains("command(s) registered", StringComparison.Ordinal))
            .ToList();
        var line = Assert.Single(summaries);
        Assert.Contains($"{expectedTotal} command(s) registered", line);
        Assert.Contains("2 starting with //", line);
    }

    [Fact]
    public void World_start_summary_logs_once_per_world_session()
    {
        var mod = NewMod("diag-multi");
        As(mod, () => Commands.Register("/pos1", _ => { }));

        Lifecycle.Phase = ServerPhase.Booting;
        Lifecycle.Phase = ServerPhase.Running;
        Events.Post(new ServerStartedEvent(1, "world-started"));

        // Second hosted world increments Lifecycle.ServerSession via ServerPhase.Booting.
        Lifecycle.Phase = ServerPhase.Booting;
        Lifecycle.Phase = ServerPhase.Running;
        Events.Post(new ServerStartedEvent(1, "world-started"));

        var summaries = Backend.Lines
            .Where(l => l.StartsWith("Info: kiln.chat:", StringComparison.Ordinal) && l.Contains("command(s) registered", StringComparison.Ordinal))
            .ToList();
        Assert.Equal(2, summaries.Count);

        // Retiring the user mod leaves Kiln's monitor subscription intact for a third session.
        mod.Retire();
        Lifecycle.Phase = ServerPhase.Booting;
        Lifecycle.Phase = ServerPhase.Running;
        Events.Post(new ServerStartedEvent(1, "world-started"));
        summaries = Backend.Lines
            .Where(l => l.StartsWith("Info: kiln.chat:", StringComparison.Ordinal) && l.Contains("command(s) registered", StringComparison.Ordinal))
            .ToList();
        Assert.Equal(3, summaries.Count);
        Assert.Contains("0 starting with //", summaries[2]);
    }

    [Fact]
    public void Slash_pass_through_logs_only_first_token_and_rate_limits_bursts()
    {
        var mod = NewMod("diag-chat");
        As(mod, () =>
        {
            Commands.Register("kept", c => c.KeepLine = true);
        });

        var now = 1_000L;
        Commands.PassThroughNow = () => now;
        Assert.Equal(UnknownCommandPolicy.PassThrough, Commands.UnknownCommands);

        // Ordinary chat must not emit pass-through diagnostics.
        Assert.False(Typed("hello world"));
        Assert.DoesNotContain(Backend.Lines, l => l.Contains("passed through", StringComparison.Ordinal));

        // A known Kiln command with KeepLine=true was handled, not an unknown pass-through.
        Assert.False(Typed("/kept arg1"));
        Assert.DoesNotContain(Backend.Lines, l => l.Contains("passed through", StringComparison.Ordinal));

        // Unregistered // command passes through; only the first token is logged, never trailing secrets.
        Assert.False(Typed("//wand secret-payload second-arg"));
        var logged = Backend.Lines.Where(l => l.StartsWith("Info:", StringComparison.Ordinal) && l.Contains("passed through", StringComparison.Ordinal)).ToList();
        var line = Assert.Single(logged);
        Assert.Contains("//wand", line);
        Assert.DoesNotContain("secret-payload", string.Join('\n', Backend.Lines));
        Assert.DoesNotContain("second-arg", string.Join('\n', Backend.Lines));

        // Immediate second pass-through is rate-limited.
        now = 2_000L;
        Assert.False(Typed("/lua another-secret"));
        logged = Backend.Lines.Where(l => l.StartsWith("Info:", StringComparison.Ordinal) && l.Contains("passed through", StringComparison.Ordinal)).ToList();
        Assert.Single(logged);
        Assert.DoesNotContain("/lua", string.Join('\n', Backend.Lines));
        Assert.DoesNotContain("another-secret", string.Join('\n', Backend.Lines));

        // Reset clock baseline for controlled cooldown testing: advancing >= 5000 ms logs the next token once.
        Commands.ResetForTests();
        Backend.Lines.Clear();
        now = 0L;
        Commands.PassThroughNow = () => now;
        Assert.False(Typed("/wand\tsecret\nmore"));
        now = 4_999L;
        Assert.False(Typed("//suppressed secret2"));
        now = 5_000L;
        Assert.False(Typed("//after_cooldown hidden-arg"));

        logged = Backend.Lines.Where(l => l.StartsWith("Info:", StringComparison.Ordinal) && l.Contains("passed through", StringComparison.Ordinal)).ToList();
        Assert.Equal(2, logged.Count);
        Assert.Contains("'/wand'", logged[0]);
        Assert.Contains("'//after_cooldown'", logged[1]);
        var allLogs = string.Join('\n', Backend.Lines);
        Assert.DoesNotContain("secret", allLogs);
        Assert.DoesNotContain("more", allLogs);
        Assert.DoesNotContain("//suppressed", allLogs);
        Assert.DoesNotContain("hidden-arg", allLogs);
    }

    [Fact]
    public void Native_pass_through_without_mod_subscription_and_reply_policy_cases()
    {
        var now = 100L;
        Commands.PassThroughNow = () => now;

        // Without any mod asking for chat lines, !Takes("/") passes through and still logs the first token.
        var prevModsAsked = Chat.ModsAsked;
        Chat.ModsAsked = false;
        try
        {
            Assert.False(Chat.OnNativeText(1, null, 0x41, "//nomod hidden-secret"));
            var lines = Backend.Lines.Where(l => l.Contains("passed through", StringComparison.Ordinal)).ToList();
            var first = Assert.Single(lines);
            Assert.Contains("'//nomod'", first);
            Assert.DoesNotContain("hidden-secret", string.Join('\n', Backend.Lines));
        }
        finally
        {
            Chat.ModsAsked = prevModsAsked;
        }

        // Under Reply policy, unknown single-slash commands get Kiln's reply (not passed through), while unregistered //
        // still passes through unconsumed and logs only the first token.
        now = 10_000L;
        Commands.UnknownCommands = UnknownCommandPolicy.Reply;
        Assert.True(Typed("/unknowncmd secret-reply"));
        Assert.Single(Backend.Lines, l => l.Contains("passed through", StringComparison.Ordinal));

        now = 20_000L;
        Assert.False(Typed("//doublepass secret-double"));
        var after = Backend.Lines.Where(l => l.Contains("passed through", StringComparison.Ordinal)).ToList();
        Assert.Equal(2, after.Count);
        Assert.Contains("'//doublepass'", after[1]);
        Assert.DoesNotContain("secret-reply", string.Join('\n', Backend.Lines));
        Assert.DoesNotContain("secret-double", string.Join('\n', Backend.Lines));
    }

    [Fact]
    public void First_token_sanitizes_control_chars_surrogates_whitespace_and_empty_prefix()
    {
        Assert.Null(Commands.FirstToken(null));
        Assert.Null(Commands.FirstToken(""));
        Assert.Null(Commands.FirstToken(" /wand secret"));
        Assert.Null(Commands.FirstToken("\t//lua secret"));
        Assert.Equal("/wand", Commands.FirstToken("/wand\nsecret\r\nmore"));
        Assert.Equal("/wand?[31m", Commands.FirstToken("/wand\u001b[31m secret"));
        Assert.Equal("/wand??", Commands.FirstToken("/wand\u0007\u007f arg"));

        var longToken = "/" + new string('a', 80) + " secret";
        var clipped = Commands.FirstToken(longToken);
        Assert.Equal("/" + new string('a', 63) + "...", clipped);

        // Surrogate pair straddling index 63..64 must not leave an unpaired high surrogate before "...".
        var withSurrogate = "/" + new string('a', 62) + "\U0001F600tail secret";
        var clippedSurrogate = Commands.FirstToken(withSurrogate);
        Assert.Equal("/" + new string('a', 62) + "...", clippedSurrogate);

        var prevPrefix = Commands.Prefix;
        Commands.Prefix = "";
        try
        {
            Assert.Null(Commands.FirstToken("private chat secret"));
        }
        finally
        {
            Commands.Prefix = prevPrefix;
        }
    }

    [Fact]
    public void Reset_for_tests_disposes_prior_subscription_and_re_subscribing_leaves_one()
    {
        // Calling ResetForTests mid-test (without Events.Reset) must drop any prior subscription so EnsureSummarySubscription
        // leaves exactly one active ServerStartedEvent handler and logs once per session.
        Commands.EnsureSummarySubscription();
        Assert.Single(Events.Subscriptions);
        Commands.ResetForTests();
        Assert.Empty(Events.Subscriptions);
        Commands.EnsureSummarySubscription();
        Assert.Single(Events.Subscriptions);
        Backend.Lines.Clear();

        Lifecycle.Phase = ServerPhase.Booting;
        Lifecycle.Phase = ServerPhase.Running;
        Events.Post(new ServerStartedEvent(1, "first-step"));
        Events.Post(new ServerStartedEvent(2, "duplicate"));

        var summaries = Backend.Lines
            .Where(l => l.StartsWith("Info: kiln.chat:", StringComparison.Ordinal) && l.Contains("command(s) registered", StringComparison.Ordinal))
            .ToList();
        var line = Assert.Single(summaries);
        Assert.Contains($"{Commands.List().Count} command(s) registered", line);
    }
}
