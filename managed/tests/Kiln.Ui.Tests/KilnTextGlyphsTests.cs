using System.Globalization;
using System.Text;
using System.Text.Json;
using Xunit;

namespace Kiln.KilnTextTests;

// The characters of Kiln's own texts against the game's fonts (kiln#260: the What's new window's "{from} → {to}" drew a "?" for the
// arrow, because the game's font has none): every text of runtime/locales/*.json is drawn in game by kiln.ui with the fonts it takes
// from the game (native/services/ui/font_group.h), and a rune none of them has is drawn as "?". tools/ui-preview/game_glyphs.json
// says which runes they have (tools/ui-preview/game_glyphs.py reads it from the game's fonts: --write makes it, --locales checks the
// locale files exactly): "base" for every language, and for a Chinese, Japanese or Korean language what its group adds. The
// launcher's texts (a web view with the system's fonts) are not these files.
public sealed partial class KilnTextKeysTests
{
    private sealed record Glyphs(HashSet<int> Base, Dictionary<string, HashSet<int>> Groups);

    private static Glyphs ReadGlyphs()
    {
        using var doc = JsonDocument.Parse(File.ReadAllBytes(Path.Combine(Root, "tools", "ui-preview", "game_glyphs.json")));
        var groups = doc.RootElement.GetProperty("groups").EnumerateObject().ToDictionary(g => g.Name, g => Runes(g.Value), StringComparer.Ordinal);
        return new Glyphs(Runes(doc.RootElement.GetProperty("base")), groups);
    }

    // ranges as "XXXX-YYYY" (hex; a single rune "XXXX"), many to a string
    private static HashSet<int> Runes(JsonElement lines)
    {
        var runes = new HashSet<int>();
        foreach (var line in lines.EnumerateArray())
            foreach (var item in line.GetString()!.Split(' ', StringSplitOptions.RemoveEmptyEntries))
            {
                var dash = item.IndexOf('-', StringComparison.Ordinal);
                var first = int.Parse(dash < 0 ? item : item[..dash], NumberStyles.HexNumber, CultureInfo.InvariantCulture);
                var last = dash < 0 ? first : int.Parse(item[(dash + 1)..], NumberStyles.HexNumber, CultureInfo.InvariantCulture);
                for (var c = first; c <= last; c++) runes.Add(c);
            }
        return runes;
    }

    // The Chinese, Japanese or Korean group a language tag draws with (the game's: ja, ko, zh-CN, zh-TW; fontgroup::language_id),
    // else null: the default layer alone.
    private static string? GlyphGroup(string tag)
    {
        var t = tag.ToLowerInvariant().Replace('_', '-');
        if (t.StartsWith("ja", StringComparison.Ordinal)) return "ja";
        if (t.StartsWith("ko", StringComparison.Ordinal)) return "ko";
        if (t is "zh-tw" or "zh-hk" or "zh-mo" || t.StartsWith("zh-hant", StringComparison.Ordinal)) return "zh-TW";
        return t.StartsWith("zh", StringComparison.Ordinal) ? "zh-CN" : null;
    }

    // the runes of a language's texts the fonts lack (tab, line feed and carriage return are layout, not glyphs)
    private static List<string> Undrawable(Glyphs glyphs, string file, Dictionary<string, string> table)
    {
        var group = GlyphGroup(Path.GetFileNameWithoutExtension(file));
        var extra = group is not null && glyphs.Groups.TryGetValue(group, out var g) ? g : new HashSet<int>();
        var problems = new List<string>();
        foreach (var (key, text) in table)
            foreach (var r in text.EnumerateRunes().Distinct())
            {
                if (r.Value is '\t' or '\n' or '\r' || glyphs.Base.Contains(r.Value) || extra.Contains(r.Value)) continue;
                var cat = Rune.GetUnicodeCategory(r);
                var shown = cat is UnicodeCategory.Control or UnicodeCategory.Format or UnicodeCategory.PrivateUse or UnicodeCategory.OtherNotAssigned
                    or UnicodeCategory.LineSeparator or UnicodeCategory.ParagraphSeparator ? "" : $" \"{r}\"";
                problems.Add($"{Path.GetFileName(file)}: '{key}' has U+{r.Value:X4}{shown}");
            }
        return problems;
    }

    [Fact]
    public void Every_text_only_has_characters_the_games_font_can_draw()
    {
        var glyphs = ReadGlyphs();
        var problems = Directory.EnumerateFiles(Path.GetDirectoryName(En)!, "*.json").Order(StringComparer.Ordinal)
            .SelectMany(f => Undrawable(glyphs, f, Table(f))).ToList();
        Assert.True(problems.Count == 0,
            "kiln.ui draws these as \"?\": the game's font has no glyph for them (tools/ui-preview/game_glyphs.json; docs/kiln/translating-game.md "
            + "\"Characters the font has\"). Write an arrow as a word (\"to\") or \"->\", and \"...\", \"-\", \"*\" for the others:\n" + string.Join("\n", problems));
    }

    [Fact]
    public void The_glyph_check_finds_what_it_is_for()
    {
        // the real data: Latin, Latin-1 and the quotes, dashes and ellipsis the texts use are in; an emoji, a check mark and a CJK
        // ideograph in a German text are not
        var real = ReadGlyphs();
        foreach (var c in "Azüß«»„“”…—–·×Жщ ") Assert.Contains((int)c, real.Base);
        Assert.DoesNotContain(0x1F600, real.Base);
        Assert.DoesNotContain((int)'✓', real.Base);
        Assert.DoesNotContain((int)'中', real.Base);
        Assert.Contains((int)'中', real.Groups["zh-CN"]);
        Assert.Contains((int)'한', real.Groups["ko"]);

        // the check on made-up data: the base for every language, a group's extras only in its language, layout characters free
        var made = new Glyphs([.. "abc …ü".Select(c => (int)c)], new(StringComparer.Ordinal) { ["ja"] = ['→', 'あ'] });
        var text = new Dictionary<string, string> { ["k.arrow"] = "a → b", ["k.mark"] = "ab✓", ["k.emoji"] = "c😀", ["k.fine"] = "ab\n\tc …ü", ["k.kana"] = "あ" };
        var de = Undrawable(made, "de.json", text);
        Assert.Equal(["de.json: 'k.arrow' has U+2192 \"→\"", "de.json: 'k.mark' has U+2713 \"✓\"", "de.json: 'k.emoji' has U+1F600 \"😀\"", "de.json: 'k.kana' has U+3042 \"あ\""], de);
        var ja = Undrawable(made, "ja.json", text);
        Assert.Equal(["ja.json: 'k.mark' has U+2713 \"✓\"", "ja.json: 'k.emoji' has U+1F600 \"😀\""], ja);
        Assert.Equal(["de.json: 'k.ctrl' has U+202E"], Undrawable(made, "de.json", new() { ["k.ctrl"] = "a\u202Eb" }));

        Assert.Null(GlyphGroup("de"));
        Assert.Null(GlyphGroup("pt-BR"));
        Assert.Equal("ja", GlyphGroup("ja"));
        Assert.Equal("ko", GlyphGroup("ko_KR"));
        Assert.Equal("zh-CN", GlyphGroup("zh-CN"));
        Assert.Equal("zh-CN", GlyphGroup("zh"));
        Assert.Equal("zh-TW", GlyphGroup("zh-Hant"));
        Assert.Equal("zh-TW", GlyphGroup("zh_TW"));
    }
}
