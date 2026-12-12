#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Which characters the game's own fonts can draw for Kiln's in-game texts: tools/ui-preview/game_glyphs.json.

kiln.ui draws every text of runtime/locales/*.json with ImGui and the fonts it takes from the game's keen::UiFontResource
(native/services/ui/font_group.h): the default language group's Latin source (Harmonique Display) and, limited to their own
rune ranges, its small fonts (Noto Serif: Cyrillic, Noto Sans Thai: Thai) for every language, and for a Chinese, Japanese
or Korean language that language's own group on top. A rune none of them has is drawn as "?" (kiln#260: the arrow of
changelog.from_to). This reads those fonts' cmap tables from the local game (the files come from game_fonts.py, with
tools/kfc, into OUT, outside the tree; never commit them), merges them as kiln.ui does, and writes or checks what is left:

    game_glyphs.py OUT --write game_glyphs.json     the data the check KilnTextKeysTests reads (no game needed there)
    game_glyphs.py OUT --check game_glyphs.json     exit 1 when the file is not what this game build's fonts say
    game_glyphs.py OUT --locales runtime/locales    exact check of every locale file against the fonts, no rounding
    (--game DIR: another game folder than kfc's default)

The file holds the runes of the Basic Multilingual Plane (ImGui's ImWchar is 16 bits): "base" for every language, and per
CJK language what its group adds. The ideograph blocks and Hangul syllables are rounded up to the whole block when the
group's font has a thousand or more of their runes (a rare ideograph the font lacks is not told by the file: --locales is
exact). Format: ranges "XXXX-YYYY" (hex, a single rune "XXXX"), many to a string.
"""
import json
import struct
import subprocess
import sys
from pathlib import Path

here = Path(__file__).resolve().parent
LANGUAGES = {"ja": 11, "ko": 13, "zh-CN": 20, "zh-TW": 21}  # keen::LanguageId (font_group.h)
BULK = [(0x3400, 0x4DBF), (0x4E00, 0x9FFF), (0xF900, 0xFAFF), (0xAC00, 0xD7A3)]  # ideographs, Hangul syllables
BULK_MIN = 1000
SMALL_FONT = 2 << 20  # font_budget.h admit_default: the default group's other fonts up to 2 MiB
BMP = 0xFFFF


def cmap(data):
    """The runes (up to U+FFFF) of an sfnt's Unicode cmap subtables, formats 4 and 12."""
    u16 = lambda at: struct.unpack_from(">H", data, at)[0]
    u32 = lambda at: struct.unpack_from(">I", data, at)[0]
    table = None
    for i in range(u16(4)):
        rec = 12 + 16 * i
        if data[rec:rec + 4] == b"cmap":
            table = u32(rec + 8)
    runes = set()
    if table is None:
        return runes
    for i in range(u16(table + 2)):
        platform, encoding, off = u16(table + 4 + 8 * i), u16(table + 6 + 8 * i), u32(table + 8 + 8 * i)
        if not (platform == 0 or (platform == 3 and encoding in (1, 10))):
            continue
        at, fmt = table + off, u16(table + off)
        if fmt == 4:
            segs = u16(at + 6) // 2
            ends, starts = at + 14, at + 16 + 2 * segs
            deltas, offsets = starts + 2 * segs, starts + 4 * segs
            for s in range(segs):
                end, start, delta, ro = u16(ends + 2 * s), u16(starts + 2 * s), u16(deltas + 2 * s), u16(offsets + 2 * s)
                for c in range(start, min(end, BMP - 1) + 1):
                    if ro:
                        gid = u16(offsets + 2 * s + ro + 2 * (c - start))
                        gid = (gid + delta) & 0xFFFF if gid else 0
                    else:
                        gid = (c + delta) & 0xFFFF
                    if gid:
                        runes.add(c)
        elif fmt == 12:
            for g in range(u32(at + 12)):
                start, end, gid = struct.unpack_from(">III", data, at + 16 + 12 * g)
                for c in range(start, min(end, BMP) + 1):
                    if gid + (c - start):
                        runes.add(c)
    return runes


class Game:
    """keen::UiFontResource's groups, read as game_fonts.py writes them into `out`."""

    def __init__(self, out, game):
        self.out, self.game = Path(out), game
        self.res = None
        self.fonts = []  # (size, file stem)
        self.groups = []  # (language mask, default, [(font, variant, [(first, last)])])
        self.cache = {}

    def fetch(self, language):
        args = [sys.executable, "-I", str(here / "game_fonts.py"), str(self.out), "--language", str(language)]
        if self.game:
            args += ["--game", self.game]
        if subprocess.run(args, capture_output=True, text=True).returncode != 0:
            sys.exit("game_glyphs: the game's fonts cannot be read (game_fonts.py failed: is the game installed?)")

    def load(self):
        res = (self.out / "UiFontResource.bin").read_bytes()

        def arr(at):
            off, n = struct.unpack_from("<iI", res, at)
            return at + off, n

        fbase, fcount = arr(0)
        for i in range(fcount):
            size, h0, h1, h2 = struct.unpack_from("<4I", res, fbase + i * 32)
            self.fonts.append((size, f"{size:x}-{h0:x}-{h1:x}-{h2:x}"))
        gbase, gcount = arr(8)
        for g in range(gcount):
            at = gbase + g * 24
            mask, default = struct.unpack_from("<Q", res, at)[0], res[at + 0x14] != 0
            sbase, scount = arr(at + 8)
            sets = []
            for k in range(scount):
                s = sbase + k * 20
                rbase, rcount = arr(s + 8)
                ranges = [struct.unpack_from("<II", res, rbase + 8 * j) for j in range(rcount)]
                sets.append((struct.unpack_from("<I", res, s)[0], res[s + 0x10], ranges))
            self.groups.append((mask, default, sets))

    def runes(self, font):
        if font not in self.cache:
            self.cache[font] = cmap((self.out / (self.fonts[font][1] + ".bin")).read_bytes())
        return self.cache[font]

    def merged(self, sets):
        """What the regular sets give together: each font's runes inside its own ranges."""
        got = set()
        for font, _, ranges in sets:
            got |= {c for c in self.runes(font) if any(a <= c <= b for a, b in ranges)}
        return got

    def base(self):
        """The default layer, for every language: the Latin source, and the other regular sets of up to 2 MiB."""
        default = next(g for g in self.groups if g[1])
        regular = [s for s in default[2] if s[1] == 0]
        return self.merged([regular[0]] + [s for s in regular[1:] if self.fonts[s[0]][0] <= SMALL_FONT])

    def group(self, language):
        mask = next(g for g in self.groups if not g[1] and g[0] >> language & 1)
        return self.merged([s for s in mask[2] if s[1] == 0])


def ranges_of(runes):
    out = []
    for c in sorted(runes):
        if out and c == out[-1][1] + 1:
            out[-1][1] = c
        else:
            out.append([c, c])
    return out


def spell(runes):
    """Ranges as hex strings, a dozen to a line."""
    items = [f"{a:04X}" if a == b else f"{a:04X}-{b:04X}" for a, b in ranges_of(runes)]
    return [" ".join(items[i:i + 12]) for i in range(0, len(items), 12)]


def parse(lines):
    runes = set()
    for item in " ".join(lines).split():
        a, _, b = item.partition("-")
        runes.update(range(int(a, 16), int(b or a, 16) + 1))
    return runes


def coarse(runes):
    """The runes with each bulk block whole where the font has BULK_MIN or more of it."""
    out = set(runes)
    for a, b in BULK:
        if sum(1 for c in runes if a <= c <= b) >= BULK_MIN:
            out.update(range(a, b + 1))
    return out


def build(game):
    base = game.base()
    groups = {tag: game.group(lang) | base for tag, lang in LANGUAGES.items()}
    return base, groups


def document(base, groups, build_id):
    return {
        "about": "Generated by tools/ui-preview/game_glyphs.py from the game's fonts; read by KilnTextKeysTests. Runes "
                 "(hex ranges) the overlay can draw: base for every language, and per Chinese, Japanese or Korean "
                 "language what its group adds (ideograph blocks and Hangul syllables whole).",
        "game": build_id,
        "base": spell(base),
        "groups": {tag: spell(coarse(runes) - base) for tag, runes in groups.items()},
    }


def build_id(game_arg):
    game = Path(game_arg) if game_arg else Path.home() / ".local/share/Steam/steamapps/common/Enshrouded"
    try:
        for line in (game.parent.parent / "appmanifest_1203620.acf").read_text().splitlines():
            if '"buildid"' in line:
                return "Enshrouded client build " + line.split('"')[3]
    except OSError:
        pass
    return "Enshrouded client"


def dump(doc):
    out = ["{"]
    for key in ("about", "game"):
        out.append(f"  {json.dumps(key)}: {json.dumps(doc[key])},")
    body = ",\n    ".join(json.dumps(x) for x in doc["base"])
    out.append(f'  "base": [\n    {body}\n  ],')
    out.append('  "groups": {')
    tags = list(doc["groups"])
    for i, tag in enumerate(tags):
        body = ",\n      ".join(json.dumps(x) for x in doc["groups"][tag])
        out.append(f'    {json.dumps(tag)}: [\n      {body}\n    ]' + ("," if i + 1 < len(tags) else ""))
    out.append("  }")
    out.append("}")
    return "\n".join(out) + "\n"


def tag_of(name):
    t = name.lower().replace("_", "-")
    if t.startswith("ja"):
        return "ja"
    if t.startswith("ko"):
        return "ko"
    if t in ("zh-tw", "zh-hk", "zh-mo") or t.startswith("zh-hant"):
        return "zh-TW"
    return "zh-CN" if t.startswith("zh") else None


def flat(d, p=""):
    for k, v in d.items():
        if isinstance(v, dict):
            yield from flat(v, p + k + ".")
        else:
            yield p + k, v


def main():
    argv = sys.argv[1:]
    if not argv or argv[0].startswith("-") or not any(a in argv for a in ("--write", "--check", "--locales")):
        print(__doc__)
        return 2
    opt = lambda name: argv[argv.index(name) + 1] if name in argv else None
    game = Game(argv[0], opt("--game"))
    game.out.mkdir(parents=True, exist_ok=True)
    for language in [0, *LANGUAGES.values()]:
        game.fetch(language)
    game.load()
    base, groups = build(game)
    status = 0
    if opt("--write"):
        Path(opt("--write")).write_text(dump(document(base, groups, build_id(opt("--game")))), encoding="utf-8")
    if opt("--check"):
        have = json.loads(Path(opt("--check")).read_text(encoding="utf-8"))
        want = document(base, groups, "")
        if parse(have["base"]) != parse(want["base"]) or any(parse(have["groups"][t]) != parse(want["groups"][t]) for t in groups):
            print(f"game_glyphs: {opt('--check')} is not what this game's fonts say: run with --write")
            status = 1
    if opt("--locales"):
        for f in sorted(Path(opt("--locales")).glob("*.json")):
            tag = tag_of(f.stem)
            allowed = groups[tag] if tag else base
            for key, text in flat(json.loads(f.read_text(encoding="utf-8"))):
                for c in dict.fromkeys(text):
                    if ord(c) not in allowed and c not in "\t\n\r":
                        print(f"{f.name}: '{key}' has {c} (U+{ord(c):04X}), which the game's fonts cannot draw")
                        status = 1
    return status


if __name__ == "__main__":
    sys.exit(main())
