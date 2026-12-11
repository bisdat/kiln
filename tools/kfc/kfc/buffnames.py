# SPDX-License-Identifier: MIT
"""The game's buff names in English (0.2.0-dev.32.37): for every keen::BuffTypeCollectionResource.buffs[] entry, its buffTypeId and
the English text of its name tag (LocaTagCollectionResource, en-US). A dedicated server has no texts, so Kiln ships this table
(managed/Kiln.Api/Data/game-buff-names.tsv) for BuffId.DisplayName there: the game's own name, not "Buff 25e2886a".

    kfc.py buff-names [-o FILE] [--build STEAM_BUILD]

The header says the client build and game data build it was read from. Names are only text: Kiln uses the table on any build
(an older name beats a made-up one), and a buff the table lacks is named as before.
"""
from .blob import Decoder
from .archive import ContentHash
from .mapmarkers import loca_table, tag_id, clean, fnv1a32


def build(kfc, types):
    """[(buffTypeId, English name)] sorted by id, for the buffs whose name tag has English text."""
    dec = Decoder(types)
    th = lambda n: fnv1a32(n.encode())
    lk = kfc.resources_of_type(th("keen::LocaTagCollectionResource"))
    coll = dec.decode("keen::LocaTagCollectionResource", kfc.read(lk[0]))
    en = next((l for l in coll["languages"] if l["language"] == "En_Us"), None)
    if en is None:
        raise SystemExit(f"buff-names: no English table among {[l['language'] for l in coll['languages']]}")
    h = en["data"]["hash"]
    texts = loca_table(kfc.read_content(ContentHash(h["size"], h["hash0"], h["hash1"], h["hash2"])))
    rows = {}
    for key in kfc.resources_of_type(th("keen::BuffTypeCollectionResource")):
        for b in dec.decode("keen::BuffTypeCollectionResource", kfc.read(key))["buffs"]:
            bid = b["buffTypeId"]["value"]
            name = clean(texts.get(tag_id(b["name"]), ""))
            if bid and name:
                rows[bid] = name
    return sorted(rows.items())


def write(rows, path, build_id="", svn=""):
    client = f"client {build_id}, " if build_id else ""
    lines = [f"# buffTypeId\tEnglish name  (the client's BuffTypeCollectionResource and en-US loca, {client}svn={svn}; tools/kfc/kfc/buffnames.py)"]
    lines += [f"{bid:08x}\t{name.replace(chr(9), ' ')}" for bid, name in rows]
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return {"buffs": len(rows), "out": str(path)}
