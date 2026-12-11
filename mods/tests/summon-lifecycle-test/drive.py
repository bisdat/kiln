#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# The summon lifecycle lab's bot: one lab bot joins (summon-lifecycle-test casts as it), logs out when the mod prints
# "summon-lifecycle-test: leave now" (the game's own logout: the final save, then the game removes it), and the script waits for
# "summon-lifecycle-test: done" in kiln.log. LAB (the lab folder), LAB_PORT (its labPort), LABBOT (tools/labbot).
import os
import sys
import time

sys.path.insert(0, os.environ["LABBOT"])
import labbot  # noqa: E402

log = os.path.join(os.environ["LAB"], "kiln", "logs", "kiln.log")
lab = labbot.Lab(int(os.environ["LAB_PORT"]))
bot = lab.spawn("Summon Bot")
print("bot", bot.info(), flush=True)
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
sys.exit(0 if done else 3)
