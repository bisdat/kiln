#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# The combat and status lab's bot: one lab bot joins (the anchor combat-status-test works next to) and stays until the mod prints
# "combat-status-test: done" in kiln.log. LAB (the lab folder), LAB_PORT (its labPort), LABBOT (tools/labbot).
import os
import sys
import time

sys.path.insert(0, os.environ["LABBOT"])
import labbot  # noqa: E402

log = os.path.join(os.environ["LAB"], "kiln", "logs", "kiln.log")
lab = labbot.Lab(int(os.environ["LAB_PORT"]))
bot = lab.spawn("Status Bot")
print("bot", bot.info(), flush=True)
deadline = time.time() + float(os.environ.get("DRIVE_SECONDS", "1100"))
done = False
while time.time() < deadline and not done:
    bot.stay(15)
    try:
        with open(log, errors="replace") as f:
            done = "combat-status-test: done" in f.read()
    except OSError:
        pass
print("DONE" if done else "TIMEOUT", flush=True)
bot.leave()
sys.exit(0 if done else 3)
