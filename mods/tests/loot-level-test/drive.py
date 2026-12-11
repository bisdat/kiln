#!/usr/bin/env python3
# kiln#244 lab driver: one bot, then each mode of LootLevelTestMod (`loot244 <mode> <template> <node> <level>`), each
# waiting for its "loot244: DONE" line in kiln.log. Env: LAB (the lab folder), LAB_PORT, LABBOT (tools/labbot), MODES
# (default all), TEMPLATE (default Enemy_Fogger_Ranger01), NODE (hex; default a tier 7 world node of build 27235125),
# LEVEL (default 50).
import os, re, sys, time

sys.path.insert(0, os.environ["LABBOT"])
import labbot  # noqa: E402

LAB = os.environ["LAB"]
KLOG = LAB + "/kiln/logs/kiln.log"
MODES = os.environ.get("MODES", "plain layer event death race tier").split()
TEMPLATE = os.environ.get("TEMPLATE", "Enemy_Fogger_Ranger01")
NODE = os.environ.get("NODE", "00026ad4")
LEVEL = os.environ.get("LEVEL", "50")
t0 = time.time()


def log(*a):
    print(f"{time.time() - t0:7.2f}s", *a, flush=True)


def since(mark):
    with open(KLOG, "rb") as f:
        f.seek(mark)
        return f.read().decode("utf-8", "replace").replace("\r", "")


lab = labbot.Lab(int(os.environ["LAB_PORT"]))
log("status", lab.status())
bot = lab.spawn("Bot Loot%d" % (int(time.time()) % 1000))
log("bot", bot.info())
try:
    log("ready", bot.ready())
except Exception as e:  # noqa: BLE001
    log("ready failed", e)
bot.stay(25)  # the first-time spawn intro
rc = 0
for mode in MODES:
    mark = os.path.getsize(KLOG)
    log("mode", mode, bot.command(f"loot244 {mode} {TEMPLATE} {NODE} {LEVEL}"))
    done = None
    for _ in range(240):
        bot.stay(1)
        text = since(mark)
        m = re.search(r"loot244: DONE \S+ pass (\d+) fail (\d+)", text)
        if m:
            done = m
            break
    for line in since(mark).splitlines():
        if "loot244:" in line or "Kiln.Combat" in line or "kiln.combat" in line:
            print("   ", line[:400], flush=True)
    if not done or int(done.group(2)) != 0:
        rc = 1
    log("mode", mode, "->", done.group(0) if done else "no DONE line")
bot.leave()
log("result rc", rc)
sys.exit(rc)
