#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The *_gf_api() helpers' fast path, over the source (1B review, test 6).

Every helper that hands kiln-ui or the core's UI services their kiln.gate.functions table must return gf::bound() first:
bind_from() looks the service up through the core's service registry (and its lock), so it may run only while no table
is bound, and it binds the one it finds, so the next call takes the fast path. The host tests count the lookups of the
helpers they drive (gf_lookup_count.h: game, backpack_scroll, menu_page, menu_scroll, popups, character_preview,
faces_depth). This check covers every helper, the ones no host test reaches too (the chat modules, menu_footer,
native_images, outline, render, upscale, the core's gf_api and entitycheck_gf_api), and that nothing else looks the
service up per call:

- each helper's first statement is `if (<ptr> = ...bound()) return <ptr>;`;
- its fallback is bind_from() or the core's static table (Windows), never a direct service lookup;
- bind_from() outside a helper only in the one-time starts (kiln-ui's start, the character preview's start);
- KILN_GATE_FUNCTIONS_SERVICE named only by the service itself.
"""
import pathlib
import re
import sys

NATIVE = pathlib.Path(__file__).resolve().parents[3]
SOURCES = sorted(
    [p for p in (NATIVE / "services/ui").glob("*.cpp")]
    + [p for p in (NATIVE / "services/ui").glob("*.h")]
    + [p for p in (NATIVE / "core/src/services").glob("*.cpp")]
    + [p for p in (NATIVE / "core/src/services").glob("*.h")]
)
# one-time starts that bind the table for everything after them: file -> bind_from() calls outside a helper
START_BINDS = {"services/ui/ui.cpp": 1, "services/ui/character_preview.cpp": 1}
SERVICE_PROVIDER = "core/src/services/game_functions_service.cpp"

DEF = re.compile(r"KilnGateFunctionsApi\s*\*\s*(\w*gf_api)\s*\([^)]*\)\s*noexcept\s*\{")
FAST = re.compile(
    r"^if\s*\(\s*const\s+(?:auto|KilnGateFunctionsApi)\s*\*\s*(\w+)\s*=\s*(?:(?:kiln::)?gate::functions::|gf::)bound\(\)\s*\)"
    r"\s*return\s+(\w+)\s*;$"
)


def code_of(text: str) -> str:
    # each line without its // comment (a "//" inside a string cuts that line short, which no check here relies on)
    return "\n".join(line.split("//", 1)[0] for line in text.splitlines())


def body_end(text: str, open_brace: int) -> int:
    depth = 0
    for i in range(open_brace, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return i
    return len(text)


def main() -> int:
    failures: list[str] = []
    helpers: list[str] = []
    for path in SOURCES:
        rel = path.relative_to(NATIVE).as_posix()
        text = code_of(path.read_text(encoding="utf-8", errors="replace"))
        spans = []
        for m in DEF.finditer(text):
            name = m.group(1)
            start = m.end() - 1
            end = body_end(text, start)
            spans.append((start, end))
            body = text[start + 1 : end]
            helpers.append(f"{rel}:{name}")
            first = " ".join(body.strip().split(";", 1)[0].split()) + ";"
            fast = FAST.match(first)
            if not fast or fast.group(1) != fast.group(2):
                failures.append(f"{rel}: {name}() does not return gf::bound() first (first statement: {first!r})")
            if "KILN_GATE_FUNCTIONS_SERVICE" in body or re.search(r"->\s*service\s*\(", body):
                failures.append(f"{rel}: {name}() looks the kiln.gate.functions service up itself")
        outside = 0
        for m in re.finditer(r"\bbind_from\s*\(", text):
            if not any(s < m.start() < e for s, e in spans) and not re.search(
                r"KilnGateFunctionsApi\s*\*\s*bind_from\s*\($", text[max(0, m.start() - 64) : m.end()]
            ):
                outside += 1
        if outside != START_BINDS.get(rel, 0):
            failures.append(
                f"{rel}: {outside} bind_from() call(s) outside a *_gf_api() helper (expected {START_BINDS.get(rel, 0)}): "
                "only a one-time start may look kiln.gate.functions up; per-call code takes a helper's gf::bound()"
            )
        if rel != SERVICE_PROVIDER and "KILN_GATE_FUNCTIONS_SERVICE" in text:
            failures.append(f"{rel}: names KILN_GATE_FUNCTIONS_SERVICE (a direct lookup): use a *_gf_api() helper")
    for rel, count in START_BINDS.items():
        if not (NATIVE / rel).exists():
            failures.append(f"{rel}: listed as a one-time start but missing (update START_BINDS)")
    if len(helpers) < 2:
        failures.append(f"found {len(helpers)} *_gf_api() helpers: the definition pattern no longer matches the source")
    for f in failures:
        print("FAIL", f)
    print(f"gf_api_bound_test: {len(helpers)} helpers checked, {len(failures)} failures")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
