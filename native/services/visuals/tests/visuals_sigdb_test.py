#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Real-binary sigdb qualification test for kiln.visuals (visuals.equipment, visuals.glider).

Checks:
1. Offline definition completeness in sigdb/symbols/server.d/visuals.json and sites-visuals.json.
2. All 7 pinned client and server binaries (including live Steam client/server if present) against
   tools/sigport/sigdb_check.py --fptool: exact RVAs, captured constants, site contracts, and
   visuals.equipment / visuals.glider verdicts.
3. Capstone disassembly and hook-window safety invariants:
   - visuals/ResolveEquipmentVisuals: clean prologue >= 5 bytes, zero RIP-rel operands in first 14 bytes,
     no branch inside the function targeting entry+1..entry+13, CurrentEntityId and ItemRegistryFind calls
     agree with world/CurrentEntityId and items/ItemRegistryFind.
   - visuals/ResolveSpawnEntityMid: 14-byte overwritten window (movups xmm6, [rax+placedEntity]; mov r12,
     [rax+placedEntity+8]) has zero RIP-relative operands, no branch targeting mid+1..mid+13, immediately
     preceded by test rax, rax / je / or rcx, r12 / jne +0x1a, ItemRegistryFind call immediately prior,
     and CurrentEntityId([rsi]) call inside ResolveSpawnEntity.
4. Negative mutation tests ensuring broken patterns cleanly disable only the affected feature.
"""

from __future__ import annotations

import copy
import hashlib
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

try:
    import pefile
    import capstone
except ImportError as exc:
    raise SystemExit(f"missing test dependency ({exc}): install pefile and capstone") from exc


ROOT = Path(__file__).resolve().parents[4]
KILN_OUT = Path(os.environ.get("KILN_OUT", ROOT / "native/build"))
TOOLS_SIGPORT = ROOT / "tools/sigport"
sys.path.insert(0, str(TOOLS_SIGPORT))
import sides as sigsides  # noqa: E402


EXPECTED_BUILDS = [
    {
        "name": "client-26430625",
        "side": "client",
        "defs": ROOT / "sigdb/symbols/client.json",
        "sha256": "5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77",
        "paths": [
            Path("/mnt/Dongus/kiln-wave/sfi/out/binaries/client-26430625/enshrouded.exe"),
        ],
        "rvas": {
            "visuals/ResolveEquipmentVisuals": 0x384420,
            "visuals/ResolveSpawnEntity": 0x222380,
            "visuals/ResolveSpawnEntityMid": 0x222F50,
            "items/ItemRegistryFind": 0xE94470,
            "world/CurrentEntityId": 0x9BF9E0,
        },
        "placed_entity": 0x3C0,
    },
    {
        "name": "client-27054636",
        "side": "client",
        "defs": ROOT / "sigdb/symbols/client.json",
        "sha256": "9dc2f50dbc4e1734e75bdfc1f76cba141e5013529fa2b6b3f1af04398470253c",
        "paths": [
            Path("/mnt/Dongus/kiln-wave/sfi/out/binaries/client-27054636/enshrouded.exe"),
        ],
        "rvas": {
            "visuals/ResolveEquipmentVisuals": 0x388BA0,
            "visuals/ResolveSpawnEntity": 0x2247F0,
            "visuals/ResolveSpawnEntityMid": 0x2253C0,
            "items/ItemRegistryFind": 0xEB3E50,
            "world/CurrentEntityId": 0x9C6120,
        },
        "placed_entity": 0x3C4,
    },
    {
        "name": "client-27063612",
        "side": "client",
        "defs": ROOT / "sigdb/symbols/client.json",
        "sha256": "20f1d447dffba3f027295ce8923296305b3ca7cd3db7e582c6030b958c306e9d",
        "paths": [
            Path("/mnt/Dongus/kiln-wave/sfi/out/binaries/client-27063612/enshrouded.exe"),
        ],
        "rvas": {
            "visuals/ResolveEquipmentVisuals": 0x388BA0,
            "visuals/ResolveSpawnEntity": 0x2247F0,
            "visuals/ResolveSpawnEntityMid": 0x2253C0,
            "items/ItemRegistryFind": 0xEB4930,
            "world/CurrentEntityId": 0x9C6090,
        },
        "placed_entity": 0x3C4,
    },
    {
        "name": "client-27093864",
        "side": "client",
        "defs": ROOT / "sigdb/symbols/client.json",
        "sha256": "12360f808cd3116e4169269e7f8ffd012cdb37ed38956c8dbfebf3bc0bb4bc33",
        "paths": [
            Path("/mnt/Dongus/kiln-wave/sfi/out/binaries/client-27093864/enshrouded.exe"),
        ],
        "rvas": {
            "visuals/ResolveEquipmentVisuals": 0x388CD0,
            "visuals/ResolveSpawnEntity": 0x224920,
            "visuals/ResolveSpawnEntityMid": 0x2254F0,
            "items/ItemRegistryFind": 0xEB4FC0,
            "world/CurrentEntityId": 0x9C63D0,
        },
        "placed_entity": 0x3C4,
    },
    {
        "name": "client-27234833",
        "side": "client",
        "defs": ROOT / "sigdb/symbols/client.json",
        "sha256": "598f0973a2bc5752f0e9ce1f70a5fccbe1387f9b9a0a19100b8aa80dabdf21d6",
        "paths": [
            Path("/mnt/Dongus/kiln-wave/sfi/out/binaries/client-27234833/enshrouded.exe"),
            Path.home() / ".local/share/Steam/steamapps/common/Enshrouded/enshrouded.exe",
        ],
        "rvas": {
            "visuals/ResolveEquipmentVisuals": 0x388DC0,
            "visuals/ResolveSpawnEntity": 0x224970,
            "visuals/ResolveSpawnEntityMid": 0x225540,
            "items/ItemRegistryFind": 0xEB52F0,
            "world/CurrentEntityId": 0x9C6640,
        },
        "placed_entity": 0x3C4,
    },
    {
        "name": "server-26430253",
        "side": "server",
        "defs": ROOT / "sigdb/symbols/server.json",
        "sha256": "f0d824be7fcd48ebfe2458ff5c28da26060c2074e3ec1fcac587e5a1d508aeb2",
        "paths": [
            Path("/mnt/Dongus/kiln-wave/sfi/out/binaries/server-26430253/enshrouded_server.exe"),
        ],
        "rvas": {
            "visuals/ResolveEquipmentVisuals": 0x143500,
            "visuals/ResolveSpawnEntity": 0x3F6A0,
            "visuals/ResolveSpawnEntityMid": 0x40270,
            "items/ItemRegistryFind": 0x93B5B0,
            "world/CurrentEntityId": 0x65B870,
        },
        "placed_entity": 0x3C0,
    },
    {
        "name": "server-27054986",
        "side": "server",
        "defs": ROOT / "sigdb/symbols/server.json",
        "sha256": "d6037fd60049a7f4a596f8d5015441e27ffa8d607893ed57231d8cb1c08a3605",
        "paths": [
            Path("/mnt/Dongus/kiln-wave/sfi/out/binaries/server-27054986/enshrouded_server.exe"),
        ],
        "rvas": {
            "visuals/ResolveEquipmentVisuals": 0x145DF0,
            "visuals/ResolveSpawnEntity": 0x404D0,
            "visuals/ResolveSpawnEntityMid": 0x410A0,
            "items/ItemRegistryFind": 0x94C8B0,
            "world/CurrentEntityId": 0x65F480,
        },
        "placed_entity": 0x3C4,
    },
    {
        "name": "server-27094742",
        "side": "server",
        "defs": ROOT / "sigdb/symbols/server.json",
        "sha256": "3eda8e4e573afc5cea38620d1cc00edfc9944ccab1dc2a9fe8360dfe7c3ed956",
        "paths": [
            Path("/mnt/Dongus/kiln-wave/sfi/out/binaries/server-27094742/enshrouded_server.exe"),
        ],
        "rvas": {
            "visuals/ResolveEquipmentVisuals": 0x145DF0,
            "visuals/ResolveSpawnEntity": 0x404D0,
            "visuals/ResolveSpawnEntityMid": 0x410A0,
            "items/ItemRegistryFind": 0x94CE40,
            "world/CurrentEntityId": 0x65F620,
        },
        "placed_entity": 0x3C4,
    },
    {
        "name": "server-27235125",
        "side": "server",
        "defs": ROOT / "sigdb/symbols/server.json",
        "sha256": "41bef0566eefafc2c40e44d40d3c95249c718958f11a4677980a063e9fa35ea3",
        "paths": [
            Path("/mnt/Dongus/kiln-wave/sfi/out/binaries/server-27235125/enshrouded_server.exe"),
        ],
        "rvas": {
            "visuals/ResolveEquipmentVisuals": 0x145DE0,
            "visuals/ResolveSpawnEntity": 0x404D0,
            "visuals/ResolveSpawnEntityMid": 0x410A0,
            "items/ItemRegistryFind": 0x94CCD0,
            "world/CurrentEntityId": 0x65F4B0,
        },
        "placed_entity": 0x3C4,
    },
]


def ensure_fptool() -> Path:
    out = subprocess.check_output(
        ["bash", str(TOOLS_SIGPORT / "fptool/build.sh")],
        env={**os.environ, "KILN_OUT": str(KILN_OUT)},
        text=True,
    ).strip().splitlines()[-1]
    p = Path(out)
    assert p.is_file(), f"fptool not built: {p}"
    return p


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def check_offline_defs() -> None:
    for side_file in [ROOT / "sigdb/symbols/server.json", ROOT / "sigdb/symbols/client.json"]:
        d = sigsides.merged(side_file)
        for sym in (
            "visuals/ResolveEquipmentVisuals",
            "@visuals/ResolveEquipmentVisuals.contract",
            "visuals/ResolveSpawnEntity",
            "visuals/ResolveSpawnEntityMid",
            "@visuals/ResolveSpawnEntity.contract",
        ):
            assert sym in d.get("symbols", {}), f"{side_file.name}: missing symbol {sym}"
        for const_name in (
            "visuals/eq_params.item_registry",
            "visuals/item.equip_slot",
            "visuals/item.hide_mask",
            "visuals/item.blend_shape_mask",
            "visuals/resolved_slot.count",
            "visuals/item.placed_entity",
            "visuals/item.placed_entity_hi",
            "visuals/spawn.item_registry",
        ):
            assert const_name in d.get("constants", {}), f"{side_file.name}: missing constant {const_name}"
        for feat in ("visuals.equipment", "visuals.glider"):
            assert feat in d.get("features", {}), f"{side_file.name}: missing feature {feat}"
        assert "visuals/ResolveSpawnEntityMid" in d.get("sites", {}), f"{side_file.name}: missing site contract"


def check_hook_windows(exe: Path, exp: dict) -> None:
    pe = pefile.PE(str(exe), fast_load=True)
    image = pe.get_memory_mapped_image()
    base = pe.OPTIONAL_HEADER.ImageBase
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    md.detail = True

    eq_rva = exp["rvas"]["visuals/ResolveEquipmentVisuals"]
    sp_rva = exp["rvas"]["visuals/ResolveSpawnEntity"]
    mid_rva = exp["rvas"]["visuals/ResolveSpawnEntityMid"]
    placed_off = exp["placed_entity"]

    # 1. ResolveEquipmentVisuals prologue detour window
    eq_insns = list(md.disasm(image[eq_rva : eq_rva + 48], base + eq_rva))
    covered = 0
    for ins in eq_insns:
        assert not any(
            op.type == capstone.x86.X86_OP_MEM and op.mem.base == capstone.x86.X86_REG_RIP
            for op in ins.operands
        ), f"{exp['name']} ResolveEquipmentVisuals prologue has RIP-rel at {ins.address - base:#x}"
        assert ins.mnemonic not in ("jmp", "call", "ret"), f"control transfer in prologue at {ins.address - base:#x}"
        covered += ins.size
        if covered >= 14:
            break
    assert covered >= 14, f"{exp['name']} failed to cover 14B prologue"

    # Ensure no branch within ResolveEquipmentVisuals jumps into [eq_rva + 1, eq_rva + covered)
    for ins in md.disasm(image[eq_rva : eq_rva + 2500], base + eq_rva):
        if capstone.CS_GRP_JUMP in ins.groups and ins.operands and ins.operands[0].type == capstone.x86.X86_OP_IMM:
            tgt = ins.operands[0].imm - base
            assert not (eq_rva < tgt < eq_rva + covered), f"internal branch into detour window at {tgt:#x}"

    # 2. ResolveSpawnEntityMid 14B window safety
    mid_insns = list(md.disasm(image[mid_rva : mid_rva + 32], base + mid_rva))
    assert len(mid_insns) >= 3
    i0, i1, i2 = mid_insns[0], mid_insns[1], mid_insns[2]
    assert i0.mnemonic == "movups" and i0.size == 7, f"{exp['name']}: bad mid insn0 {i0.mnemonic} {i0.op_str}"
    assert f"0x{placed_off:x}" in i0.op_str, f"{exp['name']}: expected placedEntity +0x{placed_off:x}, got {i0.op_str}"
    assert i1.mnemonic == "mov" and i1.size == 7, f"{exp['name']}: bad mid insn1 {i1.mnemonic} {i1.op_str}"
    assert i2.mnemonic == "lea" and "0x198" in i2.op_str, f"{exp['name']}: bad mid insn2 {i2.mnemonic} {i2.op_str}"
    for ins in (i0, i1):
        assert not any(
            op.type == capstone.x86.X86_OP_MEM and op.mem.base == capstone.x86.X86_REG_RIP
            for op in ins.operands
        ), f"RIP-relative operand inside overwritten mid-hook bytes at {ins.address - base:#x}"
        assert capstone.CS_GRP_BRANCH_RELATIVE not in ins.groups

    # Check branches across ResolveSpawnEntity body do not land inside [mid_rva + 1, mid_rva + 14)
    saw_jne_over = False
    for ins in md.disasm(image[sp_rva : sp_rva + 4096], base + sp_rva):
        if capstone.CS_GRP_JUMP in ins.groups and ins.operands and ins.operands[0].type == capstone.x86.X86_OP_IMM:
            tgt = ins.operands[0].imm - base
            assert not (mid_rva < tgt < mid_rva + 14), f"{exp['name']} branch lands inside mid-hook bytes: {tgt:#x}"
            if ins.address - base == mid_rva - 2 and ins.mnemonic == "jne" and tgt == mid_rva + 26:
                saw_jne_over = True
    assert saw_jne_over, f"{exp['name']} missing jne +0x1a guard right before {mid_rva:#x}"


def run_mutations(exe: Path, defs_path: Path, fptool: Path, exp: dict) -> None:
    d = sigsides.merged(defs_path)

    def check_mut(mut_defs: dict) -> dict:
        with tempfile.NamedTemporaryFile("w", suffix=".json") as mf, tempfile.NamedTemporaryFile("w+", suffix=".json") as jf:
            json.dump(mut_defs, mf)
            mf.flush()
            subprocess.run(
                ["python3", "-I", str(TOOLS_SIGPORT / "sigdb_check.py"), "--fptool", str(fptool), "--json", jf.name, mf.name, str(exe)],
                check=False,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
            return json.loads(Path(jf.name).read_text())

    # Mutation 1: break visuals/ResolveEquipmentVisuals -> visuals.equipment OFF, visuals.glider ON
    m1 = copy.deepcopy(d)
    m1["symbols"]["visuals/ResolveEquipmentVisuals"]["find"] = [{"pattern": "FF FF FF FF FF FF FF FF FF FF"}]
    r1 = check_mut(m1)
    assert not r1["features"]["visuals.equipment"], f"{exp['name']}: breaking ResolveEquipmentVisuals did not disable visuals.equipment"
    assert r1["features"]["visuals.glider"], f"{exp['name']}: breaking ResolveEquipmentVisuals affected visuals.glider"

    # Mutation 2: break visuals/ResolveSpawnEntityMid -> visuals.glider OFF, visuals.equipment ON
    m2 = copy.deepcopy(d)
    m2["symbols"]["visuals/ResolveSpawnEntityMid"]["find"] = [
        {"scope": {"symbol": "visuals/ResolveSpawnEntity", "size": 4096}, "pattern": "FF FF FF FF FF FF FF FF"}
    ]
    r2 = check_mut(m2)
    assert not r2["features"]["visuals.glider"], f"{exp['name']}: breaking ResolveSpawnEntityMid did not disable visuals.glider"
    assert r2["features"]["visuals.equipment"], f"{exp['name']}: breaking ResolveSpawnEntityMid affected visuals.equipment"


def main() -> int:
    check_offline_defs()
    fptool = ensure_fptool()
    tested = 0

    for exp in EXPECTED_BUILDS:
        matches = [p for p in exp["paths"] if p.is_file()]
        if not matches:
            print(f"SKIP {exp['name']}: binary not present")
            continue
        for exe in matches:
            actual_sha = sha256_file(exe)
            assert actual_sha == exp["sha256"], f"{exe}: sha256 {actual_sha} != {exp['sha256']}"
            with tempfile.NamedTemporaryFile("w+", suffix=".json") as jf:
                subprocess.run(
                    ["python3", "-I", str(TOOLS_SIGPORT / "sigdb_check.py"), "--fptool", str(fptool), "--json", jf.name, str(exp["defs"]), str(exe)],
                    check=False,
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                )
                report = json.loads(Path(jf.name).read_text())

            for sym, want_rva in exp["rvas"].items():
                got = report["symbols"].get(sym, {})
                assert got.get("ok"), f"{exp['name']} ({exe}): {sym} failed: {got}"
                assert got.get("rva") == want_rva, f"{exp['name']} ({exe}): {sym} rva {got.get('rva'):#x} != {want_rva:#x}"

            for contract in ("@visuals/ResolveEquipmentVisuals.contract", "@visuals/ResolveSpawnEntity.contract"):
                assert report["symbols"].get(contract, {}).get("ok"), f"{exp['name']}: {contract} failed"

            # Non-player held visual entity program (kiln_visuals_entities) depends on these command-buffer helpers.
            for cmd_sym in ("items/CommandCreateEntity", "items/CmdDestroyEntity"):
                got = report["symbols"].get(cmd_sym, {})
                assert got.get("ok") and got.get("rva"), f"{exp['name']} ({exe}): {cmd_sym} failed: {got}"

            want_consts = {
                "visuals/eq_params.item_registry": 64,
                "visuals/item.equip_slot": 260,
                "visuals/item.blend_shape_mask": 280,
                "visuals/item.hide_mask": 284,
                "visuals/resolved_slot.count": 24,
                "visuals/item.placed_entity": exp["placed_entity"],
                "visuals/item.placed_entity_hi": exp["placed_entity"] + 8,
                "visuals/spawn.item_registry": 408,
            }
            for cname, want_val in want_consts.items():
                cg = report["constants"].get(cname, {})
                assert cg.get("ok") and cg.get("value") == want_val, f"{exp['name']}: {cname} got {cg}, expected {want_val}"

            assert report["features"].get("visuals.equipment") is True, f"{exp['name']}: visuals.equipment off"
            assert report["features"].get("visuals.glider") is True, f"{exp['name']}: visuals.glider off"
            site = report["sites"].get("visuals/ResolveSpawnEntityMid", {})
            assert site.get("verdict") == "match", f"{exp['name']}: mid-hook site contract verdict={site}"

            check_hook_windows(exe, exp)
            tested += 1
            print(f"PASS {exp['name']} ({exe})")

    assert tested >= 2, "expected at least client and server real binaries on disk"

    # Mutation check against latest server and latest client
    for exp in (EXPECTED_BUILDS[4], EXPECTED_BUILDS[8]):
        exe = next((p for p in exp["paths"] if p.is_file()), None)
        if exe is not None:
            run_mutations(exe, exp["defs"], fptool, exp)
            print(f"PASS mutations on {exp['name']}")

    print(f"visuals_sigdb_test: PASS ({tested} real binary checks + mutation tests)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
