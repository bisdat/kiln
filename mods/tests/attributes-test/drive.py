#!/usr/bin/env python3
# The attributes lab (lane attr-core, 0.2.0-dev.32.37): one lab bot, the /at commands of attributes-test.
#   check: Player.Attribute (kiln.attributes, the game's AttrFind) and Player.Attributes (NetworkPlayerAttributes)
#   apply/after: a status whose Modifies name two attributes by Kiln's stand-in GUIDs and two by the game's own GUIDs moves
#   each by exactly its amount, and the screen's copy follows; clear/cleared: they come back.
# Env: LAB (the lab folder), LAB_PORT (its labPort), LABBOT (tools/labbot).
import os, sys, time

sys.path.insert(0, os.environ["LABBOT"])
import labbot  # noqa: E402

t0 = time.time()
passed = failed = 0


def log(*a):
    print(f"{time.time() - t0:7.2f}s", *a, flush=True)


def run(bot, line):
    global passed, failed
    rep = bot.command(line)
    out = rep.get("output") or rep.get("out") or ""
    if isinstance(out, list):
        out = "\n".join(out)
    log(f"/{line}: found={rep.get('found')} done={rep.get('done')} denied={rep.get('denied')} error={rep.get('error')}")
    for ln in str(out).splitlines():
        log("  " + ln)
        passed += ln.startswith("PASS ")
        failed += ln.startswith("FAIL ")
    if not out:
        log("  (no output) " + repr(rep)[:400])
    return rep


lab = labbot.Lab(int(os.environ["LAB_PORT"]))
log("status", lab.status())
bot = lab.spawn("Attr Bot")
log("bot", bot.info())
# a bot sends no input, so the game never marks it ready and never spawns its character (docs/re/labbot.md,
# "Readiness"): labbot-test's ready op says it is, then the game plays the first-time spawn and the character has a place
log("ready", lab.call("ready", id=bot.id, ready=True))
for _ in range(90):
    try:
        log("position", bot.position())
        break
    except labbot.LabBotError as e:
        time.sleep(1)
else:
    log("FAIL the bot never got a position")
time.sleep(2)  # a few steps in the world: NetworkPlayerAttributes is filled each step
run(bot, "at check")
run(bot, "at apply")
time.sleep(4)
run(bot, "at after")
run(bot, "at clear")
time.sleep(4)
run(bot, "at cleared")
bot.leave()
log(f"DONE passed {passed} failed {failed}")
sys.exit(0 if failed == 0 and passed > 0 else 1)
