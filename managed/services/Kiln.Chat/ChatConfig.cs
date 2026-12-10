// SPDX-License-Identifier: MIT
// kiln/config/chat.json: Kiln.Chat's server settings (docs/kiln/services/chat.md, "Server settings").
using System.Text.Json;

namespace Kiln;

/// <summary><c>chat.json</c> in the config folder (<c>kiln/config</c>, or the active profile's configDir). Unknown keys
/// are ignored; a missing file, or a key it does not set, leaves the code's value. Read when first needed and again
/// whenever the file changes, so an edit applies without a restart.</summary>
internal static class ChatConfig
{
    private static readonly object Lock = new();
    private static WatchedFiles.Text? _text;  // what the values below were parsed from
    private static UnknownCommandPolicy? _unknownCommands;
    private static bool? _rich, _plainClickHints;
    private static IReadOnlyDictionary<string, ChatText>? _prefixes;

    public static string? FilePath
    {
        get
        {
            try
            {
                return Path.Combine(KilnPaths.Config, "chat.json");
            }
            catch
            {
                return null;
            }
        }
    }

    /// <summary>The file's <c>"unknownCommands"</c>: <c>"reply"</c> or <c>"passThrough"</c>; null when it doesn't say.</summary>
    public static UnknownCommandPolicy? UnknownCommands
    {
        get
        {
            lock (Lock)
            {
                Refresh();
                return _unknownCommands;
            }
        }
    }

    /// <summary>The file's <c>"rich"</c>: false sends every line plain (no kiln:chatlines RichLine); null when it doesn't say.</summary>
    public static bool? Rich
    {
        get
        {
            lock (Lock)
            {
                Refresh();
                return _rich;
            }
        }
    }

    /// <summary>The file's <c>"plainClickHints"</c>: a rich line's plain text ends with its run commands in brackets
    /// (" (/home)"); null when it doesn't say (on).</summary>
    public static bool? PlainClickHints
    {
        get
        {
            lock (Lock)
            {
                Refresh();
                return _plainClickHints;
            }
        }
    }

    /// <summary>The file's <c>"prefixes"</c>: mod id (or "kiln") -> the prefix of its rich lines (markup, ChatText.Parse);
    /// null when it doesn't say.</summary>
    public static IReadOnlyDictionary<string, ChatText>? Prefixes
    {
        get
        {
            lock (Lock)
            {
                Refresh();
                return _prefixes;
            }
        }
    }

    // The file as the last off-tick look found it (WatchedFiles: no disk here after the first read; HTR, 2026-12-10, a stat
    // at every use on the server tick held the hosted world on a slow disk), parsed again when it changed.
    private static void Refresh()
    {
        var path = FilePath;
        var text = path is null ? null : WatchedFiles.Get(path);
        if (ReferenceEquals(text, _text)) return;
        _text = text;
        _unknownCommands = null;
        _rich = _plainClickHints = null;
        _prefixes = null;
        if (text is null || !text.Exists) return;
        try
        {
            if (text.Content is null) throw new IOException(text.Error ?? "not read");
            using var doc = JsonDocument.Parse(text.Content, new JsonDocumentOptions
            {
                CommentHandling = JsonCommentHandling.Skip,
                AllowTrailingCommas = true,
            });
            _unknownCommands = Parse(doc.RootElement, out var error);
            if (error is not null) Backend.Current.Log(0, LogLevel.Warn, $"kiln.chat: {path}: {error}");
            else if (_unknownCommands is { } u)
                Backend.Current.Log(0, LogLevel.Info, $"kiln.chat: {path}: unknown commands {(u == UnknownCommandPolicy.Reply ? "get Kiln's reply" : "pass through")}");
            (_rich, _plainClickHints, _prefixes) = ParseRich(doc.RootElement, out var errors);
            foreach (var msg in errors) Backend.Current.Log(0, LogLevel.Warn, $"kiln.chat: {path}: {msg}");
        }
        catch (Exception e)
        {
            Backend.Current.Log(0, LogLevel.Warn, $"kiln.chat: {path} unreadable ({e.Message}); defaults");
        }
    }

    /// <summary>The <c>unknownCommands</c> key of a chat.json root; null (and no error) when absent.</summary>
    internal static UnknownCommandPolicy? Parse(JsonElement root, out string? error)
    {
        error = null;
        if (root.ValueKind != JsonValueKind.Object) return null;
        foreach (var p in root.EnumerateObject())
        {
            if (p.Name != "unknownCommands") continue;
            var v = p.Value.ValueKind == JsonValueKind.String ? p.Value.GetString()!.Replace("-", "").Replace("_", "").ToLowerInvariant() : null;
            switch (v)
            {
                case "reply": return UnknownCommandPolicy.Reply;
                case "passthrough": return UnknownCommandPolicy.PassThrough;
                default:
                    error = $"unknownCommands must be \"reply\" or \"passThrough\", not {p.Value.GetRawText()}; ignored";
                    return null;
            }
        }
        return null;
    }

    /// <summary>The rich-line keys of a chat.json root (GitHub issue 44 phase 2): <c>"rich"</c>, <c>"plainClickHints"</c>
    /// (booleans) and <c>"prefixes"</c> (an object of mod id -> markup). A bad value is reported and left out.</summary>
    internal static (bool? Rich, bool? PlainClickHints, IReadOnlyDictionary<string, ChatText>? Prefixes) ParseRich(JsonElement root,
        out List<string> errors)
    {
        errors = [];
        bool? rich = null, hints = null;
        Dictionary<string, ChatText>? prefixes = null;
        if (root.ValueKind != JsonValueKind.Object) return (null, null, null);
        foreach (var p in root.EnumerateObject())
        {
            switch (p.Name)
            {
                case "rich" or "plainClickHints":
                    if (p.Value.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
                    {
                        errors.Add($"{p.Name} must be true or false, not {p.Value.GetRawText()}; ignored");
                        break;
                    }
                    if (p.Name == "rich") rich = p.Value.GetBoolean();
                    else hints = p.Value.GetBoolean();
                    break;
                case "prefixes":
                    if (p.Value.ValueKind != JsonValueKind.Object)
                    {
                        errors.Add("prefixes must be an object of mod id -> markup; ignored");
                        break;
                    }
                    prefixes = new Dictionary<string, ChatText>(StringComparer.OrdinalIgnoreCase);
                    foreach (var e in p.Value.EnumerateObject())
                    {
                        if (e.Value.ValueKind != JsonValueKind.String) errors.Add($"prefixes.{e.Name} must be a string; ignored");
                        else if (!ChatText.TryParse(e.Value.GetString()!, out var t, out var why)) errors.Add($"prefixes.{e.Name}: {why}; ignored");
                        else prefixes[e.Name] = t;
                    }
                    break;
            }
        }
        return (rich, hints, prefixes);
    }

    /// <summary>Test hook: read the file again at the next use.</summary>
    internal static void ResetForTests()
    {
        lock (Lock)
        {
            _text = null;
            _unknownCommands = null;
            _rich = _plainClickHints = null;
            _prefixes = null;
        }
    }
}
