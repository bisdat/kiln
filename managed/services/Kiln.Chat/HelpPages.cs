// SPDX-License-Identifier: MIT
// /help in pages for a Kiln client with clickable chat lines (GitHub #44 phase 3, DESIGN 4.2 "/help paging"): a header,
// 8 commands per page (click one to put it in the chat field) and a line with [< prev] [next >] (run /help N) and
// [browse] (the Kiln menu's Commands section). Every other reader (vanilla clients, other loaders, a Kiln without
// clickable lines, the console) gets /help exactly as before, and "/help 2" stays an unknown command for them.
using System.Globalization;

namespace Kiln;

internal static class HelpPages
{
    internal const int PerPage = 8;

    /// <summary>What the source's client draws (tests replace it).</summary>
    internal static Func<EntityId, ChatClientFeatures> Features = Chat.ClientFeatures;

    /// <summary>The source is a player whose Kiln client draws rich lines and can click them.</summary>
    internal static bool Paged(CommandSource source)
    {
        if (!source.IsPlayer || source.Player.IsNone) return false;
        const ChatClientFeatures needed = ChatClientFeatures.Rich | ChatClientFeatures.Click;
        try { return (Features(source.Player) & needed) == needed; }
        catch (Exception e) when (e is InvalidOperationException or KilnUnavailableException) { return false; }
    }

    /// <summary>"2" -> 2 (1-9999); anything else null.</summary>
    internal static int? PageNumber(string word) =>
        word.Length is > 0 and <= 4 && word.All(char.IsAsciiDigit) && int.Parse(word, CultureInfo.InvariantCulture) is var n && n >= 1 ? n : null;

    internal static int PageCount(int commands) => Math.Max(1, (commands + PerPage - 1) / PerPage);

    /// <summary>The page's rich lines (header, commands, navigation). A page past the end shows the last one.</summary>
    internal static List<ChatText> Lines(IReadOnlyList<CommandInfo> commands, int page)
    {
        var prefix = Commands.Prefix;
        var pages = PageCount(commands.Count);
        page = Math.Clamp(page, 1, pages);
        var lines = new List<ChatText>
        {
            ChatText.Of($"Commands (page {page} of {pages}):").Color(TextColor.Gold),
        };
        foreach (var c in commands.Skip((page - 1) * PerPage).Take(PerPage))
        {
            var line = ChatText.Of(prefix + c.Name).Color(TextColor.Aqua)
                .OnClick(ClickAction.Suggest(prefix + c.Name + " "))
                .OnHover(ChatText.Of($"Click to put {prefix}{c.Name} in the chat field"));
            var text = ChatText.Empty.Append(line);
            if (c.Description.Length > 0) text = text.Append(ChatText.Of(" - " + Cut(c.Description, 200)).Color(TextColor.Gray));
            lines.Add(text);
        }
        lines.Add(Navigation(prefix, page, pages));
        return lines;
    }

    private static ChatText Navigation(string prefix, int page, int pages)
    {
        var nav = ChatText.Empty;
        nav = nav.Append(Button("[< prev]", page > 1 ? $"{prefix}help {page - 1}" : null, $"Click for page {page - 1}"));
        nav = nav.Append(" ");
        nav = nav.Append(Button("[next >]", page < pages ? $"{prefix}help {page + 1}" : null, $"Click for page {page + 1}"));
        nav = nav.Append(" ");
        nav = nav.Append(ChatText.Of("[browse]").Color(TextColor.Green)
            .OnClick(ClickAction.Internal("commands"))
            .OnHover(ChatText.Of("Click to open the command list in the Kiln menu")));
        return nav.Append(ChatText.Of($"  {prefix}help <command> explains one.").Color(TextColor.Gray));
    }

    private static ChatText Button(string label, string? run, string hover) => run is null
        ? ChatText.Of(label).Color(TextColor.DarkGray)
        : ChatText.Of(label).Color(TextColor.Green).OnClick(ClickAction.Run(run)).OnHover(ChatText.Of(hover));

    private static string Cut(string s, int max)
    {
        if (s.Length <= max) return s;
        var n = max - 3;
        if (char.IsHighSurrogate(s[n - 1])) n--;  // never half a character
        return s[..n] + "...";
    }

    internal static bool IncludeServerPrefix(CommandSource source)
    {
        if (!source.IsPlayer || source.Player.IsNone) return true;
        var (hosting, local) = ChatLinesNetwork.LocalState();
        return !(hosting && !local.IsNone && source.Player == local);
    }

    internal static void Reply(CommandContext ctx, IReadOnlyList<CommandInfo> commands, int page)
    {
        var serverPrefix = IncludeServerPrefix(ctx.Source);
        foreach (var line in Lines(commands, page)) ctx.ReplyRich(line, serverPrefix);
    }

    internal static void ResetForTests() => Features = Chat.ClientFeatures;
}
