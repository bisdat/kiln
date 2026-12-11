#!/usr/bin/env python3
# The animals lab's bot (kiln#257): one lab bot joins, stays where it spawned while animals-lab runs beside it (the game's
# animal behaviour runs only with a player within 150 m), and leaves when kiln.log says "animals-lab: done".
# Env: LAB (the lab folder), LAB_PORT (its labPort), LABBOT (tools/labbot of a dev.32 tree).
import os, sys, time

sys.path.insert(0, os.environ.get("LABBOT", os.path.join(os.path.dirname(__file__), "../../../tools/labbot")))
import labbot  # noqa: E402

KLOG = os.environ["LAB"] + "/kiln/logs/kiln.log"
lab = labbot.Lab(int(os.environ["LAB_PORT"]))
print("status", lab.status(), flush=True)
bot = lab.spawn(f"Bot Animals {int(time.time()) % 100000}")
print("bot", bot.info(), flush=True)
deadline = time.time() + float(os.environ.get("SECONDS_MAX", "900"))
done = None
while time.time() < deadline:
    bot.stay(10)
    with open(KLOG, "rb") as f:
        lines = f.read().decode("utf-8", "replace").splitlines()
    done = next((ln for ln in lines if "animals-lab: done" in ln), None)
    if done:
        break
bot.leave()
print("DONE", done or "no 'animals-lab: done' line in time", flush=True)
sys.exit(0 if done and " 0 FAIL" in done else 1)
