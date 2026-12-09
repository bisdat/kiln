#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""client_offline_resources: copies of the client resources the offline client proof writes (client-only step 3; kilnctl
regproof client_offline.rs, regmap/README.md "Client records").

    client_offline_resources.py --root <Kiln tree> --archive <client game folder> --refl <client reflection dump> --out <folder>

The client-local rows (schema side client, joinedClient localOnly; a mapped boot or live row of a registry whose entries exist on
the client) name the resources their entries are in (which of them the harness proves is its own: a live row only through a
conversion lifted into native registry/live_conv.h): a single resource by its GUID, the first 64 resources of a type, an array
registry's resource. Each is copied from the game's own archive (regmap_check.py game_archive: the `.bak` pair a mod loader kept
when it patched the archive, else the folder's pair, the same read-only reader the client mirror's candidate uses) into
<folder>/<guid>.<type hash>.<part>.bin, with <folder>/resources.json: the archive's identity, the rows and each copy's SHA-256.
The game folder is only read (never written, no save read); <folder> holds the game's data and stays outside the repository.
"""
import argparse
import hashlib
import json
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "kfc"))

import registrygen as rg  # noqa: E402
import regmap_check as rc  # noqa: E402

KINDS = ("single", "resource", "array")
FIRST = 64  # a resource registry: its first resources (the proof samples the first entry that gives a sample)


def local(spec):
    return spec.spec.get("side", "both") == "client" and spec.spec.get("joinedClient") == "localOnly"


def client_offline_rows(root):
    """registry -> (entries, [fields]): the client-local boot and live rows whose resources the client offline proof copies."""
    model = rg.load(root)
    maps = rc.load_regmap(root)
    out = {}
    for name, reg in sorted(model.registries.items()):
        m = maps.get(name)
        if reg.instance or reg.assets or reg.function or m is None:
            continue
        e = m.get("entries") or {}
        if not rc.applicable(e.get("side", "both"), "client") or e.get("kind") not in KINDS:
            continue
        specs = {r.path: r for r in reg.rows}
        for f, row in sorted((m.get("rows") or {}).items()):
            spec = specs.get(f)
            parent = specs.get(f.split("[]")[0]) if "[]" in f else None
            if (spec is None or spec.read_only or row.get("state") == "unmapped" or row.get("backend") not in ("boot", "live") or not local(spec)
                    or (parent is not None and not local(parent))):
                continue
            out.setdefault(name, (e, []))[1].append(f)
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--root", required=True, help="the Kiln tree (regmap/common, schema)")
    ap.add_argument("--archive", required=True, help="the client's game folder (only read)")
    ap.add_argument("--refl", required=True, help="the client exe's reflection dump (kfc.py types --closure)")
    ap.add_argument("--out", required=True, help="the folder for the copies (outside the repository and the game folder)")
    a = ap.parse_args(argv)
    root, game, out = Path(a.root).resolve(), Path(a.archive).resolve(), Path(a.out).resolve()
    for inside in (root, game):
        if out == inside or inside in out.parents:
            print(f"client_offline_resources: {out} is inside {inside}: copies go outside the tree and the game folder", file=sys.stderr)
            return 2
    # A fresh directory cannot contain output links (or hard links) into the tree or the game folder.
    # Never truncate an existing destination, including resources.json.
    if out.exists():
        print(f"client_offline_resources: {out} already exists: copies need a new folder", file=sys.stderr)
        return 2
    hashes = {t["name"]: t["hash"] for t in json.loads(Path(a.refl).read_text(encoding="utf-8"))["types"] if "hash" in t}
    rows = client_offline_rows(root)
    archive, backup = rc.game_archive(game)
    try:
        out.mkdir(parents=True, exist_ok=True)
        resources, problems, copied = [], [], set()
        for name, (e, fields) in rows.items():
            rtype = e.get("resourceType", "")
            if rtype not in hashes:
                problems.append(f"{name}: the client reflection has no {rtype}")
                continue
            keys = archive.resources_of_type(hashes[rtype])
            if e.get("kind") == "single":
                keys = [k for k in keys if k.guid == str(e.get("resourceGuid", "")).lower()]
            keys = keys[:1] if e.get("kind") == "array" else keys[:FIRST]
            if not keys:
                problems.append(f"{name}: the archive has no {rtype}" + (f" {e.get('resourceGuid')}" if e.get("kind") == "single" else ""))
            for k in keys:
                # one copy of a resource several registries are in (the UI bundle: difficultyUi, mapZoom, intro)
                if (k.guid, k[1], k[2]) in copied:
                    continue
                copied.add((k.guid, k[1], k[2]))
                data = archive.read(k)
                f = out / f"{k.guid}.{k[1]:08x}.{k[2]}.bin"
                f.write_bytes(data)
                resources.append({"registry": name, "guid": k.guid, "type": rtype, "part": k[2], "file": str(f),
                                  "sha256": hashlib.sha256(data).hexdigest(), "size": len(data)})
        manifest = {"format": 1, "kind": "registry-client-offline-resources", "archive": rc.archive_identity(archive, backup),
                    "rows": sorted(f"{n}.{f}" for n, (_, fs) in rows.items() for f in fs), "resources": resources, "problems": problems}
    finally:
        archive.close()
    (out / "resources.json").write_text(json.dumps(manifest, indent=1) + "\n", encoding="utf-8")
    print(f"client_offline_resources: {len(resources)} resource(s) of {len(manifest['rows'])} client-local row(s) copied"
          f"{' from the .bak pair' if backup else ''} into {out}")
    for p in problems:
        print(f"client_offline_resources: {p}", file=sys.stderr)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
