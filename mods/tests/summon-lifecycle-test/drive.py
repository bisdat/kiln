#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# The summon lifecycle lab's bot: one lab bot joins (summon-lifecycle-test casts as it), logs out when the mod prints
# "summon-lifecycle-test: leave now" (the game's own logout: the final save, then the game removes it), and the script waits for
# "summon-lifecycle-test: done" in kiln.log. A second bot, "Death Bot", joins for the caster-death check (the mod kills it).
# LAB (the lab folder), LAB_PORT (its labPort), LABBOT (tools/labbot); under `tools/run lab` KILN_LAB_DIR and KILN_LAB_PORT, and
# tools/labbot of the worktree (the driver's cwd).
import os
import sys
import time

sys.path.insert(0, os.environ.get("LABBOT") or os.path.join(os.getcwd(), "tools", "labbot"))
import labbot  # noqa: E402

lab_dir = os.environ.get("LAB") or os.environ["KILN_LAB_DIR"]
log = os.path.join(lab_dir, "kiln", "logs", "kiln.log")
lab = labbot.Lab(int(os.environ.get("LAB_PORT") or os.environ["KILN_LAB_PORT"]))


def spawn(name):
    for attempt in range(4):  # a lab's first start may still stream the world in: "no spawn position" (record state 6)
        try:
            return lab.spawn(name)
        except labbot.LabBotError as e:
            print("spawn", name, attempt + 1, e, flush=True)
            time.sleep(60)
    return None


bot = spawn("Summon Bot")
if bot is None:
    sys.exit(4)
print("bot", bot.info(), flush=True)
death = spawn("Death Bot")
print("death bot", death.info() if death else None, flush=True)
deadline = time.time() + float(os.environ.get("DRIVE_SECONDS", "1100"))
left = done = False


def text():
    try:
        with open(log, errors="replace") as f:
            return f.read()
    except OSError:
        return ""


while time.time() < deadline and not done:
    if left:
        lab.peer.pump(5)
    else:
        bot.stay(5)
    t = text()
    done = "summon-lifecycle-test: done" in t
    if not left and "summon-lifecycle-test: leave now" in t:
        print("leave", bot.leave(), flush=True)
        left = True
print("DONE" if done else "TIMEOUT", flush=True)
if not left:
    bot.leave()
if death is not None:
    try:
        print("death bot leave", death.leave(), flush=True)
    except labbot.LabBotError as e:
        print("death bot leave", e, flush=True)
sys.exit(0 if done else 3)
