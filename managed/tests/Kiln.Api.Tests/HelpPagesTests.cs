// SPDX-License-Identifier: MIT
// /help in pages (GitHub #44 phase 3, DESIGN 4.2): a player whose Kiln client draws and clicks rich lines gets a header, 8
// commands per page and [< prev] [next >] [browse]; everyone else (and "/help 2" for them) gets today's /help unchanged.
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Xunit;

namespace Kiln.Api.Tests;

public sealed class HelpPagesTests : KilnTest
{
    private static readonly EntityId A = new(21);

    public HelpPagesTests()
    {
        HelpPages.ResetForTests();
        ChatLinesNetwork.ResetForTests();
        Chat.ServerPrefix = "[Server] ";
        Chat.ServerLines = ServerLineStyle.Notice;
        Chat.ResetRichForTests();
        ChatConfig.ResetForTests();
    }

    public override void Dispose()
    {
        HelpPages.ResetForTests();
        ChatLinesNetwork.ResetForTests();
        Chat.ServerPrefix = "[Server] ";
        Chat.ServerLines = ServerLineStyle.Notice;
        Chat.ResetRichForTests();
        ChatConfig.ResetForTests();
        base.Dispose();
    }

    private void Many(int n)
    {
        for (var i = 0; i < n; i++) Commands.Register($"zz{i:D2}", _ => { }, CommandPermission.Everyone, "", $"command {i}");
    }

    [Fact]
    public void Help_pages_have_a_header_8_commands_and_prev_next_browse()
    {
        Many(20);
        var list = Commands.List(CommandSource.ForPlayer(A, "a"));
        var pages = HelpPages.PageCount(list.Count);
        var first = HelpPages.Lines(list, 1);
        Assert.Equal($"Commands (page 1 of {pages}):", first[0].Plain);
        Assert.Equal(8 + 2, first.Count);
        var cmd = first[1];
        Assert.StartsWith("/" + list[0].Name, cmd.Plain);
        var suggest = cmd.Children[0].Click!;
        Assert.Equal((ClickKind.Suggest, "/" + list[0].Name + " "), (suggest.Kind, suggest.Value));
        var nav = first[^1];
        var clicks = Actions(nav).ToList();
        Assert.Equal(new[] { (byte)0, (byte)5 }, clicks.Select(c => c.WireKind));  // page 1: no prev; next; browse
        Assert.Equal("/help 2", clicks[0].Value);
        Assert.Equal("commands", clicks[1].Value);
        Assert.StartsWith("[< prev] [next >] [browse]", nav.Plain);

        var last = HelpPages.Lines(list, 999);  // past the end: the last page
        Assert.Equal($"Commands (page {pages} of {pages}):", last[0].Plain);
        Assert.Equal(new[] { $"/help {pages - 1}", "commands" }, Actions(last[^1]).Select(c => c.Value));
        Assert.All(first.Concat(last), l => ChatLinesCodec.Write(new ChatRichLine(0x80000001, ChatLineCategory.CommandReply, "kiln", l)));
    }

    private static IEnumerable<ClickAction> Actions(ChatText t)
    {
        if (t.Click is { } c) yield return c;
        foreach (var k in t.Children)
            foreach (var a in Actions(k)) yield return a;
    }

    [Theory]
    [InlineData(ChatClientFeatures.None, false)]
    [InlineData(ChatClientFeatures.Rich, false)]
    [InlineData(ChatClientFeatures.Click, false)]
    [InlineData(ChatClientFeatures.Rich | ChatClientFeatures.Click, true)]
    public void Only_a_player_whose_client_draws_and_clicks_rich_lines_gets_pages(ChatClientFeatures features, bool paged)
    {
        HelpPages.Features = _ => features;
        Assert.Equal(paged, HelpPages.Paged(CommandSource.ForPlayer(A, "a")));
        Assert.False(HelpPages.Paged(CommandSource.Console));
    }

    [Fact]
    public void Help_for_everyone_else_is_unchanged_and_help_2_stays_an_unknown_command_for_them()
    {
        Many(20);
        var who = new Player { Entity = A, Name = "a", SteamId = 76561190000000021, State = PlayerState.InGame,
            Permissions = PlayerPermissions.EditWorld, PermissionsKnown = true };
        Permissions.FindPlayer = id => id == A ? who : null;
        Permissions.FindPlayerBySteamId = id => id == who.SteamId ? who : null;
        Permissions.Register(Commands.Find("help")!.PermissionNode, PermissionLevel.Everyone);  // the reset store forgot the built-in node
        var player = CommandSource.ForPlayer(A, "a");
        HelpPages.Features = _ => ChatClientFeatures.None;
        var plain = Commands.Execute(player, "help");
        Assert.True(plain.Ok, plain.Error);
        Assert.StartsWith("Commands: /", plain.Output[0]);
        Assert.Equal("/help <command> explains one.", plain.Output[^1]);
        Assert.False(Commands.Execute(player, "help 2").Ok);

        HelpPages.Features = _ => ChatClientFeatures.Rich | ChatClientFeatures.Click;
        var paged = Commands.Execute(player, "help 2");
        Assert.True(paged.Ok);
        Assert.StartsWith("Commands (page 2 of ", paged.Output[0]);
        Assert.StartsWith("Commands (page 1 of ", Commands.Execute(player, "help").Output[0]);
        Assert.StartsWith("/help", Commands.Execute(player, "help help").Output[0]);  // a command name still explains it
    }

    [Fact]
    public void Single_slash_commands_precede_double_slash_commands_in_help_list()
    {
        Permissions.Register(Commands.Find("help")!.PermissionNode, PermissionLevel.Everyone);
        var mod = NewMod("order");
        As(mod, () =>
        {
            Commands.Register("/aa", _ => { });
            Commands.Register("/wand", _ => { });
            Commands.Register("/undo", _ => { });
            Commands.Register("alpha", _ => { });
            Commands.Register("zulu", _ => { });
        });

        var names = Commands.List(CommandSource.ForPlayer(A, "a")).Select(c => c.Name).ToList();
        Assert.Equal(["alpha", "help", "zulu", "/aa", "/undo", "/wand"], names);

        var firstPage = HelpPages.Lines(Commands.List(CommandSource.ForPlayer(A, "a")), 1);
        Assert.StartsWith("/alpha", firstPage[1].Plain);
        Assert.StartsWith("/help", firstPage[2].Plain);
        Assert.StartsWith("/zulu", firstPage[3].Plain);
        Assert.StartsWith("//aa", firstPage[4].Plain);
    }

    private sealed unsafe class FakeChat : IDisposable
    {
        private static FakeChat? _current;
        private readonly Chat.TableTagged* _table;
        private readonly FakeServiceRegistration _registration;
        public readonly List<(uint To, string Line, uint Tag2, bool Spoken)> PlainCalls = [];

        public FakeChat(FakeBackend backend)
        {
            _current = this;
            _table = (Chat.TableTagged*)NativeMemory.AllocZeroed((nuint)sizeof(Chat.TableTagged));
            _table->Base.Base.Header = new ServiceHeader { Size = (uint)sizeof(Chat.TableTagged), Version = 1 };
            _table->Base.Base.Subscribe = &Subscribe;
            _table->Base.Base.Unsubscribe = &Unsubscribe;
            _table->Base.Base.Send = &Send;
            _table->Base.Base.Say = &Say;
            _table->Base.Base.Players = &Players;
            _table->Base.Base.FindPlayer = &FindPlayer;
            _table->Base.Base.Status = &Status;
            _table->Base.Base.Inject = &Inject;
            _table->Base.Base.LastLine = &LastLine;
            _table->Base.SendBy = &SendBy;
            _table->Base.SayBy = &SayBy;
            _table->Base.InjectBy = &InjectBy;
            _table->SendTaggedBy = &SendTaggedBy;
            ClearCachedTable();
            _registration = new FakeServiceRegistration(backend.Tables, "kiln.chat", (nint)_table);
        }

        private static void ClearCachedTable() => Chat.ResetTableForTests();

        public void Dispose()
        {
            _registration.Dispose();
            ClearCachedTable();
            if (ReferenceEquals(_current, this)) _current = null;
            NativeMemory.Free(_table);
        }

        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static int Subscribe(ulong owner, delegate* unmanaged[Cdecl]<Chat.NativeMessage*, void*, byte> cb, void* user, ulong* handle)
        {
            if (handle != null) *handle = 1;
            return 0;
        }

        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static int Unsubscribe(ulong handle) => 0;

        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static int Players(Chat.NativePlayer* buf, uint cap, uint* count) { if (count != null) *count = 0; return 0; }

        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static int FindPlayer(uint entity, Chat.NativePlayer* player) => 2;

        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static int Status(Chat.NativeStatus* status) => 0;

        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static int Inject(uint connection, NativeStr text) => 0;

        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static int LastLine(Chat.NativeLineInfo* info, byte* buf, nuint cap) => 2;

        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static int InjectBy(ulong owner, uint connection, NativeStr text) => 0;

        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static int Send(uint to, NativeStr text, uint* delivered) => Record(to, text, 0, false, delivered);

        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static int SendBy(ulong owner, uint to, NativeStr text, uint* delivered) => Record(to, text, 0, false, delivered);

        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static int SendTaggedBy(ulong owner, uint to, NativeStr text, uint tag2, uint* delivered) => Record(to, text, tag2, false, delivered);

        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static int Say(uint speaker, NativeStr text, uint to) => Record(to, text, 0, true, null);

        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static int SayBy(ulong owner, uint speaker, NativeStr text, uint to) => Record(to, text, 0, true, null);

        private static int Record(uint to, NativeStr text, uint tag2, bool spoken, uint* delivered)
        {
            _current?.PlainCalls.Add((to, text.ToString(), tag2, spoken));
            if (delivered != null) *delivered = 1;
            return 0;
        }
    }

    private (CommandSource Host, CommandSource Guest) SetupHelpPrefixPlayers()
    {
        var remote = new EntityId(22);
        var hostPlayer = new Player
        {
            Entity = A, Name = "host", SteamId = 76561190000000021, State = PlayerState.InGame,
            Permissions = PlayerPermissions.EditWorld, PermissionsKnown = true,
        };
        var remotePlayer = new Player
        {
            Entity = remote, Name = "guest", SteamId = 76561190000000022, State = PlayerState.InGame,
            Permissions = PlayerPermissions.EditWorld, PermissionsKnown = true,
        };
        Permissions.FindPlayer = id => id == A ? hostPlayer : id == remote ? remotePlayer : null;
        Permissions.FindPlayerBySteamId = id => id == hostPlayer.SteamId ? hostPlayer : id == remotePlayer.SteamId ? remotePlayer : null;
        Permissions.Register(Commands.Find("help")!.PermissionNode, PermissionLevel.Everyone);
        As(NewMod("ux"), () =>
        {
            Commands.Register("aa-ux", _ => { }, CommandPermission.Everyone, "", "first command");
            Commands.Register("ux-ping", c => c.Reply("pong"), CommandPermission.Everyone);
            Commands.Register("ux-richping", c => c.ReplyRich(ChatText.Of("richpong")), CommandPermission.Everyone);
        });
        return (CommandSource.ForPlayer(A, "host"), CommandSource.ForPlayer(remote, "guest"));
    }

    [Fact]
    public void Paged_help_omits_server_prefix_for_hosted_local_player()
    {
        var (hostSource, _) = SetupHelpPrefixPlayers();
        using var chat = new FakeChat(Backend);
        var richDelivered = new List<ChatRichLine>();
        ChatLinesNetwork.LocalState = () => (true, A);
        ChatLinesNetwork.LocalFeatures = () => ChatClientFeatures.Rich | ChatClientFeatures.Click;
        ChatLinesNetwork.LocalDeliver = body => { richDelivered.Add(ChatLinesCodec.Read(body)); return true; };
        HelpPages.Features = id => id == A ? ChatClientFeatures.Rich | ChatClientFeatures.Click : ChatClientFeatures.None;

        Assert.True(Commands.Execute(hostSource, "help").Ok);
        Assert.NotEmpty(richDelivered);
        Assert.All(richDelivered, line => Assert.DoesNotContain("[Server] ", line.Root.Plain));
        Assert.All(chat.PlainCalls, c => Assert.DoesNotContain("[Server] ", c.Line));
        Assert.StartsWith("Commands (page 1 of ", richDelivered[0].Root.Plain);
    }

    [Fact]
    public void Plain_and_spoken_help_omit_server_prefix_for_hosted_local_player()
    {
        var (hostSource, _) = SetupHelpPrefixPlayers();
        using var chat = new FakeChat(Backend);
        ChatLinesNetwork.LocalState = () => (true, A);
        ChatLinesNetwork.LocalFeatures = () => ChatClientFeatures.None;
        HelpPages.Features = _ => ChatClientFeatures.None;

        Assert.True(Commands.Execute(hostSource, "help").Ok);
        Assert.NotEmpty(chat.PlainCalls);
        Assert.All(chat.PlainCalls, c => Assert.DoesNotContain("[Server] ", c.Line));
        Assert.Contains(chat.PlainCalls, c => c.Line.StartsWith("Commands: /aa-ux", StringComparison.Ordinal));

        chat.PlainCalls.Clear();
        Assert.True(Commands.Execute(hostSource, "help aa-ux").Ok);
        Assert.NotEmpty(chat.PlainCalls);
        Assert.All(chat.PlainCalls, c => Assert.DoesNotContain("[Server] ", c.Line));
        Assert.Contains(chat.PlainCalls, c => c.Line.StartsWith("/aa-ux - first command", StringComparison.Ordinal));

        chat.PlainCalls.Clear();
        Chat.ServerLines = ServerLineStyle.Spoken;
        Assert.True(Commands.Execute(hostSource, "help").Ok);
        Assert.NotEmpty(chat.PlainCalls);
        Assert.All(chat.PlainCalls, c => Assert.True(c.Spoken && !c.Line.Contains("[Server] ", StringComparison.Ordinal)));
    }

    [Fact]
    public void Mod_commands_and_remote_or_dedicated_help_keep_server_prefix()
    {
        var (hostSource, guestSource) = SetupHelpPrefixPlayers();
        using var chat = new FakeChat(Backend);
        var richDelivered = new List<ChatRichLine>();
        ChatLinesNetwork.LocalState = () => (true, A);
        ChatLinesNetwork.LocalFeatures = () => ChatClientFeatures.Rich | ChatClientFeatures.Click;
        ChatLinesNetwork.LocalDeliver = body => { richDelivered.Add(ChatLinesCodec.Read(body)); return true; };
        HelpPages.Features = _ => ChatClientFeatures.None;

        Assert.True(Commands.Execute(hostSource, "ux-ping").Ok);
        Assert.Equal("[Server] pong", Assert.Single(chat.PlainCalls).Line);

        chat.PlainCalls.Clear();
        Assert.True(Commands.Execute(hostSource, "ux-richping").Ok);
        Assert.Equal("[Server] richpong", Assert.Single(chat.PlainCalls).Line);
        Assert.Equal("[Server] richpong", Assert.Single(richDelivered).Root.Plain);

        chat.PlainCalls.Clear();
        Assert.True(Commands.Execute(guestSource, "help").Ok);
        Assert.NotEmpty(chat.PlainCalls);
        Assert.All(chat.PlainCalls, c => Assert.StartsWith("[Server] ", c.Line));

        ChatLinesNetwork.LocalState = () => (false, EntityId.None);
        chat.PlainCalls.Clear();
        Assert.True(Commands.Execute(hostSource, "help").Ok);
        Assert.NotEmpty(chat.PlainCalls);
        Assert.All(chat.PlainCalls, c => Assert.StartsWith("[Server] ", c.Line));
    }

    [Fact]
    public void Help_one_explains_double_slash_commands_and_omits_server_prefix_for_local_host()
    {
        var (hostSource, guestSource) = SetupHelpPrefixPlayers();
        As(NewMod("double-help"), () =>
        {
            Commands.Register("/wand", _ => { }, CommandPermission.Everyone, "<pos>", "double wand");
            Commands.Register("pair", _ => { }, CommandPermission.Everyone, "", "single pair");
            Commands.Register("/pair", _ => { }, CommandPermission.Everyone, "", "double pair");
        });
        using var chat = new FakeChat(Backend);
        ChatLinesNetwork.LocalState = () => (true, A);
        HelpPages.Features = _ => ChatClientFeatures.None;

        Assert.True(Commands.Execute(hostSource, "help //wand").Ok);
        Assert.Contains(chat.PlainCalls, c => c.Line == "//wand - double wand");

        chat.PlainCalls.Clear();
        Assert.True(Commands.Execute(hostSource, "help /wand").Ok);
        Assert.Contains(chat.PlainCalls, c => c.Line == "//wand - double wand");

        chat.PlainCalls.Clear();
        Assert.True(Commands.Execute(hostSource, "help //pair").Ok);
        Assert.Contains(chat.PlainCalls, c => c.Line == "//pair - double pair");

        chat.PlainCalls.Clear();
        Assert.True(Commands.Execute(hostSource, "help /pair").Ok);
        Assert.Contains(chat.PlainCalls, c => c.Line == "/pair - single pair");

        chat.PlainCalls.Clear();
        Assert.True(Commands.Execute(guestSource, "help //wand").Ok);
        Assert.Contains(chat.PlainCalls, c => c.Line == "[Server] //wand - double wand");
    }
}
