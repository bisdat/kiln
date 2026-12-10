#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The plugins a Kiln runtime must hold, and a check that a runtime holds them all (no silent omissions).

Kiln is the universal loader: every compatibility plugin ships in every release, installed by default on both sides.
The expected list comes from the source tree, so a new plugin is expected as soon as it exists:

  - kiln/plugins/kiln-<p>.dll for each native/plugins/<p>/CMakeLists.txt (component core; kiln-emf: emf; kiln-greeneye:
    greeneye, a default part players may leave out because some antivirus tools flag it), unless
    that CMakeLists.txt says "Builds no plugin" (native/plugins/compat: the plugins' shared code and host tests);
  - EMF's Lua host, manifest, source pointer and licenses (component emf, kiln/plugins/emf-lua/);
  - kiln/plugins/<name>.dll for each GPL plugin gpl/<name>/Cargo.toml (component eml for kiln-eml);
  - ShroudForge's runtime kiln/plugins/shroudforge/{shroudforge-runtime,kfc-runtime}.dll (component shroudforge),
    whenever its adapter is in the tree (an uninitialized submodule is an error, never an opt-out);
  - Enshwick's loader kiln/plugins/enshwick/enshwick.dll, its LICENSE.txt and enshwick.tag (component enshwick), which
    kiln-enshwick runs when the game has no copy of its own (needs native/plugins/enshwick).

Each must be in the runtime's manifest (kiln-runtime.json files[], or a staged component folder), non-empty, in the
expected component, and that component must be default and for both sides.

  plugins.py check --src <tree> <runtime.zip | stage dir>
  plugins.py list --src <tree>
"""
import argparse
import glob
import json
import os
import sys
import zipfile

MANIFEST = "kiln-runtime.json"
SIDES = ("server", "client")
# the opt-out a native/plugins/<p>/CMakeLists.txt carries when the folder is no plugin (compat: shared code + tests)
NO_PLUGIN = "Builds no plugin"
# Kiln's own plugins that are a component of their own instead of core's (tools/package/stage.sh)
OWN_PART = {"emf": "emf", "greeneye": "greeneye"}


def expected(src):
    """[(path, component)] the runtime of the tree at src must hold."""
    out = []
    for cm in sorted(glob.glob(os.path.join(src, "native", "plugins", "*", "CMakeLists.txt"))):
        p = os.path.basename(os.path.dirname(cm))
        if NO_PLUGIN in open(cm, encoding="utf-8").read():
            continue  # shared code and host tests (native/plugins/compat)
        out.append((f"kiln/plugins/kiln-{p}.dll", OWN_PART.get(p, "core")))
    if ("kiln/plugins/kiln-emf.dll", "emf") in out:
        out += [(f"kiln/plugins/emf-lua/{name}", "emf") for name in
                ("lua.dll", "mod.json", "EMF-LICENSE.txt", "Lua-LICENSE.txt", "SOURCE.txt")]
    for ws in sorted(glob.glob(os.path.join(src, "gpl", "*", "Cargo.toml"))):
        name = os.path.basename(os.path.dirname(ws))
        out.append((f"kiln/plugins/{name}.dll", "eml" if name == "kiln-eml" else name))
    if (os.path.isdir(os.path.join(src, "native", "plugins", "shroudforge"))
            or os.path.isfile(os.path.join(src, "third_party", "shroudforge", "kiln", "build.sh"))):
        out += [("kiln/plugins/shroudforge/shroudforge-runtime.dll", "shroudforge"),
                ("kiln/plugins/shroudforge/kfc-runtime.dll", "shroudforge")]
    if os.path.isdir(os.path.join(src, "native", "plugins", "enshwick")):
        out += [("kiln/plugins/enshwick/enshwick.dll", "enshwick"), ("kiln/plugins/enshwick/LICENSE.txt", "enshwick"),
                ("kiln/plugins/enshwick/enshwick.tag", "enshwick")]
    # Kiln's interpreter (component sfi, MIT), and kiln-eml's archive inspector for each
    # platform the launcher and kilnctl run on (component eml, GPL-3; tools/sfi/sfi_stage.py checks the rest of them)
    if os.path.isfile(os.path.join(src, "crates", "sfi", "kiln-sfi", "Cargo.toml")):
        out.append(("kiln/plugins/kiln-sfi.dll", "sfi"))
    if os.path.isfile(os.path.join(src, "gpl", "kiln-eml", "kiln-eml", "src", "kiln_eml_inspect.rs")):
        out += [("kiln/tools/eml-inspect/linux-x86_64/kiln-eml-inspect", "eml"),
                ("kiln/tools/eml-inspect/windows-x86_64/kiln-eml-inspect.exe", "eml")]
    return out


def from_zip(path):
    """(components, {path: (component, size)}) of a runtime zip's manifest."""
    with zipfile.ZipFile(path) as z:
        m = json.loads(z.read(MANIFEST))
    return m.get("components") or {}, {f["path"]: (f.get("component"), f.get("size", 0)) for f in m.get("files") or []}


def from_stage(stage):
    """(components, {path: (component, size)}) of a stage folder (tools/package/stage.sh)."""
    with open(os.path.join(stage, MANIFEST), encoding="utf-8") as f:
        m = json.load(f)
    files = {}
    for comp in sorted(os.listdir(stage)):
        root = os.path.join(stage, comp)
        if not os.path.isdir(root):
            continue
        for d, _, names in os.walk(root):
            for n in names:
                full = os.path.join(d, n)
                files[os.path.relpath(full, root).replace(os.sep, "/")] = (comp, os.path.getsize(full))
    return m.get("components") or {}, files


def problems(exp, components, files):
    out = []
    for path, comp in exp:
        got = files.get(path)
        if got is None:
            out.append(f"{path}: missing (expected in component {comp})")
            continue
        if got[0] != comp:
            out.append(f"{path}: in component {got[0]}, expected {comp}")
        if not got[1]:
            out.append(f"{path}: empty")
        c = components.get(got[0])
        if c is None:
            out.append(f"{path}: component {got[0]} is not in the manifest")
            continue
        if not c.get("default", True):
            out.append(f"{path}: component {got[0]} is not installed by default")
        missing_sides = [s for s in SIDES if s not in (c.get("sides") or [])]
        if missing_sides:
            out.append(f"{path}: component {got[0]} is not for {', '.join(missing_sides)}")
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    c = sub.add_parser("check")
    c.add_argument("--src", required=True)
    c.add_argument("runtime", help="a runtime zip or a stage folder")
    ls = sub.add_parser("list")
    ls.add_argument("--src", required=True)
    a = ap.parse_args(argv)
    exp = expected(a.src)
    if a.cmd == "list":
        for path, comp in exp:
            print(f"{comp:<12} {path}")
        return 0
    if not exp:
        print(f"plugins: no plugins expected from {a.src} (not a Kiln tree?)", file=sys.stderr)
        return 1
    components, files = from_stage(a.runtime) if os.path.isdir(a.runtime) else from_zip(a.runtime)
    bad = problems(exp, components, files)
    if (any(comp == "shroudforge" for _, comp in exp)
            and not os.path.isfile(os.path.join(a.src, "third_party", "shroudforge", "kiln", "build.sh"))):
        bad.append("ShroudForge source is missing: initialize third_party/shroudforge (git submodule update --init --recursive)")
    for p in bad:
        print(f"plugins: {p}", file=sys.stderr)
    if bad:
        print(f"plugins: FAIL: {len(bad)} problem(s) in {a.runtime}", file=sys.stderr)
        return 1
    for path, comp in exp:
        print(f"  {comp:<12} {path:<52} {files[path][1]:>10}")
    print(f"plugins: OK: all {len(exp)} expected plugin files in {a.runtime}, in default components for both sides")
    return 0


if __name__ == "__main__":
    sys.exit(main())
