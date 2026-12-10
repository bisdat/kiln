// SPDX-License-Identifier: MIT
using System.Text;

namespace Kiln;

/// <summary>
/// Writes every new-content definition (items and recipes of every mod, data pack and server sync, placeholders) to
/// <c>kiln/state/content-definitions.json</c> whenever the list changes, so tools outside the game (the Kiln
/// Launcher's save editor) can name and draw items defined in C# code. Format:
/// <c>{"format": 1, "written": "&lt;RFC 3339 UTC&gt;", "definitions": [ … ]}</c>, the array being exactly
/// <see cref="NewContent.DefinitionsJson"/> (kind, guid, id, name, base, mod, state, displayName, iconFile,
/// placeholder, definition: the normalized data-pack form). Replaced atomically (tmp + rename). Checked every 25 ticks
/// from the content service tick; costs one native call when nothing changed.
/// </summary>
internal static class DefinitionsExport
{
    private static volatile string? _last;
    private static int _warned;

    public static string FilePath => Path.Combine(KilnPaths.State, "content-definitions.json");

    public static void Tick()
    {
        if (!NewContent.Available) return;
        try
        {
            var json = NewContent.DefinitionsJson();
            if (json == _last) return;
            var file = FilePath;
            var text = new StringBuilder(json.Length + 96)
                .Append("{\"format\": 1, \"written\": \"").Append(DateTime.UtcNow.ToString("yyyy-MM-ddTHH:mm:ssZ"))
                .Append("\", \"definitions\": ").Append(json).Append("}\n").ToString();
            // written off the tick (HTR, 2026-12-10: a write on the server tick waits for the disk); a write that fails is
            // tried again at a later check, off the tick too
            _last = json;
            OffTickWriter.Write(file, text, e =>
            {
                _last = null;
                Warn(e);
            });
        }
        catch (Exception e)
        {
            Warn(e);
        }
    }

    private static void Warn(Exception e)
    {
        if (Interlocked.Exchange(ref _warned, 1) != 0) return;
        try { Backend.Current.Log(0, LogLevel.Warn, $"Kiln.Content: could not write {FilePath}: {e.Message}"); } catch { }
    }
}
