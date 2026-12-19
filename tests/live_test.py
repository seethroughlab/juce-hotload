"""The live audio path and reloading, on miniaudio's null device (no sound card needed).

usage: live_test.py <juce-hotload> <Test Sine.clap> <Test Sine v2.clap>
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request

APP, SYNTH, SYNTH2 = sys.argv[1], sys.argv[2], sys.argv[3]
failures = 0
# What play remembers goes to a folder of the test's own.
os.environ["JUCE_HOTLOAD_STATE_DIR"] = tempfile.mkdtemp(prefix="jhl-memory-")


# Late blocks allowed where none should be: 0, unless the machine is a shared one that stalls now and then
# (CI sets JUCE_HOTLOAD_LATE_OK; a GitHub Mac runner has taken 140 ms over one 3 ms block).
LATE_OK = int(os.environ.get("JUCE_HOTLOAD_LATE_OK", "0"))


def check(name, ok, detail=""):
    global failures
    print(("ok   " if ok else "FAIL ") + name + (f"  ({detail})" if detail else ""))
    if not ok:
        failures += 1


def events(stdout):
    out = []
    for line in stdout.splitlines():
        if line.startswith("{"):
            try:
                out.append(json.loads(line))
            except ValueError:
                pass
    return out


def play(*args, plugin=SYNTH, env=None, timeout=60):
    e = dict(os.environ)
    e.update(env or {})
    p = subprocess.run([APP, "play", plugin, "--null-device", "--json", *args], capture_output=True, text=True,
                       env=e, timeout=timeout)
    ev = events(p.stdout)
    summary = next((x for x in reversed(ev) if x.get("event") == "summary"), {})
    return p.returncode, summary, p.stderr, ev


# 2 s at 48 kHz in 256-frame blocks is 375 blocks.
rc, r, err, _ = play("--seconds", "2", "--pattern", "arp")
check("plays", rc == 0 and r.get("blocks", 0) > 300, f"rc {rc}, {r}, {err.strip()[-200:]}")
check("mostly on time", r.get("late", 999) <= r.get("blocks", 0) // 20, str(r))
check("makes sound", r.get("peak", 0) > 0.1, str(r))

rc, r, _, _ = play("--seconds", "1", "--pattern", "none")
check("silent with no notes", rc == 0 and r.get("peak", 1) < 1e-6, str(r))

# A plugin slower than real time: every block is late, the app keeps going and quits cleanly.
rc, r, err, _ = play("--seconds", "1", env={"JHL_TEST_SLOW_MS": "20"})
check("slow plugin: late blocks, no hang", rc == 0 and r.get("late", 0) > 20, f"rc {rc}, {r}")

# A plugin that crashes: the app notices and says so.
# The helper's audio thread starts after the app has sent its first block: that block must still be answered.
rc, r, err, ev = play("--seconds", "2", env={"JHL_TEST_LIVE_START_MS": "60"})
stats = [x for x in ev if x.get("event") == "stats"]
check("a late-starting audio thread still plays", rc == 0 and not r.get("hung") and r.get("blocks", 0) > 200
      and bool(stats) and stats[-1].get("peak", 0) > 0.1, str(r))

rc, r, err, ev = play("--seconds", "3", env={"JHL_TEST_CRASH_AFTER": "50"})
check("crash is reported", rc == 3 and r.get("crashed") is True and any(x.get("event") == "crashed" for x in ev),
      f"rc {rc}, {r}")

# A plugin that stops answering altogether is reported as hung, and the app still quits on time.
rc, r, err, _ = play("--seconds", "5", env={"JHL_TEST_SLOW_MS": "10000"}, timeout=40)
check("hang is reported", rc == 0 and r.get("hung") is True, f"rc {rc}, {r}")

rc, _, err, _ = play("--pattern", "nonsense")
check("unknown pattern refused", rc == 64, f"rc {rc}")

# Reloading: play a "build" of version 1, overwrite it with version 2 while it plays, and check that version 2 is
# swapped in with version 1's state (its gain, 0.5, rather than version 2's default 0.2), with no late blocks and
# no silent second.
work = tempfile.mkdtemp(prefix="jhl-reload-")
build = os.path.join(work, "Test Sine.clap")
shutil.copyfile(SYNTH, build)


def rebuild(src, after):
    time.sleep(after)
    tmp = build + ".tmp"
    shutil.copyfile(src, tmp)
    os.replace(tmp, build)   # as a linker would; works because the app never loads the build itself


threading.Thread(target=rebuild, args=(SYNTH2, 2.5), daemon=True).start()
rc, r, err, ev = play("--seconds", "6", "--pattern", "chord", "--settle", "300", plugin=build)
reloads = [x for x in ev if x.get("event") == "reloaded"]
check("a new build is reloaded", rc == 0 and len(reloads) == 1, f"rc {rc}, {r}, {err.strip()[-300:]}")
if reloads:
    check("it is the new build", reloads[0]["info"].get("version") == "2.0.0", str(reloads[0].get("info")))
    check("its state was carried over", reloads[0].get("state") == "carried", str(reloads[0].get("state")))
stats = [x for x in ev if x.get("event") == "stats"]
check("no late blocks across the reload", r.get("late", 1) <= LATE_OK, str(r))
check("no silent second", len(stats) >= 4 and all(x.get("peak", 0) > 0.1 for x in stats),
      str([round(x.get("peak", 0), 3) for x in stats]))
# A chord of three voices peaks near 3 x gain: 1.5 with version 1's state, 0.6 if version 2 started fresh.
check("the state is heard (gain 0.5, not 0.2)", bool(stats) and stats[-1].get("peak", 0) > 1.0,
      str([round(x.get("peak", 0), 3) for x in stats]))
check("one swap", r.get("swaps") == 1, str(r))

# A broken build: the old one keeps playing.
shutil.copyfile(SYNTH, build)
def break_it():
    time.sleep(2.0)
    with open(build + ".tmp", "wb") as f:
        f.write(b"not a plugin")
    os.replace(build + ".tmp", build)
threading.Thread(target=break_it, daemon=True).start()
rc, r, err, ev = play("--seconds", "5", "--pattern", "chord", "--settle", "300", plugin=build)
failed = [x for x in ev if x.get("event") == "reload_failed"]
stats = [x for x in ev if x.get("event") == "stats"]
check("a broken build is refused", rc == 0 and len(failed) == 1, f"rc {rc}, {r}")
check("and the last one keeps playing", stats and all(x.get("peak", 0) > 0.1 for x in stats),
      str([round(x.get("peak", 0), 3) for x in stats]))

# After a crash, the next build starts with the state saved before it.
shutil.copyfile(SYNTH, build)
threading.Thread(target=rebuild, args=(SYNTH2, 4.0), daemon=True).start()
rc, r, err, ev = play("--seconds", "7", "--pattern", "chord", "--settle", "300", plugin=build,
                      env={"JHL_TEST_CRASH_AFTER": "300"})
kinds = [x.get("event") for x in ev]
reloads = [x for x in ev if x.get("event") == "reloaded"]
check("a crash, then the next build plays", "crashed" in kinds and len(reloads) >= 1, str(kinds))
shutil.rmtree(work, ignore_errors=True)

# Typed while it plays: the groove changes at a bar line, without a late block or an answer missed.
p = subprocess.Popen([APP, "play", SYNTH, "--null-device", "--json", "--seconds", "9", "--pattern", "dense"],
                     stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
head = ""
while '"event":"playing"' not in head:   # the first run of a new build can be slow to start
    got = p.stdout.readline()
    if not got:
        break
    head += got
for wait, line in ((1.5, "]"), (2.5, "groove waltz"), (2.0, "tempo 180"), (0.2, "nonsense")):
    time.sleep(wait)
    p.stdin.write(line + "\n")
    p.stdin.flush()
out, _ = p.communicate(timeout=30)
ev = events(head + out)
asked = [x for x in ev if x.get("event") == "groove"]
r = next((x for x in ev if x.get("event") == "summary"), {})
check("typed commands are understood", [x.get("pattern") for x in asked] == ["sparse", "waltz", None]
      and asked[2].get("tempo") == 180, str(asked))
check("an unknown one is said", any(x.get("event") == "command_error" for x in ev))
check("every change happened", r.get("pattern_changes") == 3, str(r))
check("and the audio ran on", p.returncode == 0 and r.get("late", 999) <= r.get("blocks", 0) // 20, str(r))

# Pause: silence and a beat that stands still, then on from the same place; a beat asked for meanwhile plays at once.
p = subprocess.Popen([APP, "play", SYNTH, "--null-device", "--json", "--no-window", "--seconds", "14", "--pattern", "dense"],
                     stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
at = None
head = ""
while '"event":"playing"' not in head:
    got = p.stdout.readline()
    if not got:
        break
    head += got
    for x in events(got):
        at = x.get("url", at)


def look():
    base, _, token = at.partition("#")
    with urllib.request.urlopen(urllib.request.Request(base + "state", headers={"X-Hotload": token}), timeout=5) as r:
        return json.loads(r.read())


def say(line, wait):
    p.stdin.write(line + "\n")
    p.stdin.flush()
    time.sleep(wait)


time.sleep(1.5)
running = look()
say("pause", 0.8)
a = look()
time.sleep(2.2)
b = look()
say("play", 0.7)
c = look()
say("pause", 0.5)
say("groove waltz", 0.8)
d = look()
out, _ = p.communicate(timeout=30)
ev = events(head + out)
quiet = [x.get("peak", 1) for x in ev if x.get("event") == "stats"]
check("it runs, then pause stands still", not running["paused"] and a["paused"] and a["beats"] == b["beats"] > running["beats"],
      f"{running['beats']} {a['beats']} {b['beats']}")
check("and is silent", min(quiet) < 1e-4 and max(quiet) > 0.1, str(quiet))
check("play carries on from there", not c["paused"] and 0 < c["beats"] - b["beats"] < 3, f"{b['beats']} {c['beats']}")
check("a beat asked for while paused plays", not d["paused"] and d["pattern"] == "waltz" and d["tempo"] == 100, str(d["tempo"]))

# The page: its state, notes played from it, the same commands, and nobody else's requests.
p = subprocess.Popen([APP, "play", SYNTH, "--null-device", "--json", "--no-window", "--seconds", "8", "--pattern", "none"],
                     stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
url = None
for line in p.stdout:
    ev = events(line)
    if ev and ev[0].get("event") == "panel":
        url = ev[0]["url"]
    if ev and ev[0].get("event") == "playing":
        break


base, _, token = (url or "").partition("#")   # the session's token rides after '#'


def ask(path, body=None, headers=None):
    req = urllib.request.Request(base + path, data=body.encode("latin1") if body is not None else None, headers=headers or {})
    try:
        with urllib.request.urlopen(req, timeout=5) as r:
            return r.status, r.read().decode()
    except urllib.error.HTTPError as e:
        return e.code, ""


check("the page is served", url and "<canvas" in ask("")[1], str(url))
mine = {"X-Hotload": token}
check("the address carries a token", len(token) == 32, str(url))
check("a command without its header is refused", ask("command", "quit")[0] == 403)
check("or with the wrong token", ask("command", "quit", {"X-Hotload": "1"})[0] == 403)
check("the state needs it too", ask("state")[0] == 403 and ask("state", headers=mine)[0] == 200)
check("another host name is refused", ask("state", headers={"Host": "example.com", **mine})[0] == 403)
check("a note can be played", ask("note", "64", mine)[0] == 200)
time.sleep(0.5)
state = json.loads(ask("state", headers=mine)[1])
check("and is shown as played by hand", [n[1:] for n in state["notes"]] == [[64, 0.9, True]], str(state["notes"]))
check("the plugin and the pattern are shown", state["plugin"]["instrument"] and state["pattern"] == "none", str(state)[:300])
ask("command", "groove waltz", mine)
time.sleep(1)
check("a command from the page works", json.loads(ask("state", headers=mine)[1])["pattern"] == "waltz")
track = b"\x00\x90\x48\x7f\x60\x80\x48\x00\x00\xff\x2f\x00"
song = b"MThd\x00\x00\x00\x06\x00\x00\x00\x01\x00\x60MTrk" + len(track).to_bytes(4, "big") + track
check("something that is no MIDI file is refused", ask("midi?name=x.mid", "hello", mine)[0] == 422)
check("a MIDI file can be sent", ask("midi?name=..%2F..%2FOne%20note.mid", song.decode("latin1"), mine)[0] == 200)
time.sleep(1)
state = json.loads(ask("state", headers=mine)[1])
groups = {g["name"]: [i["id"] for i in g["items"]] for g in state["library"]}
check("it is kept under its own name, and plays", "One note" in groups.get("Unsorted", []) and state["playing"] == "One note"
      and any(n[1] == 72 for n in state["notes"]), str(groups.get("Unsorted")) + str(state["playing"]))
check("the library starts with its folders", list(groups)[:6] == ["Drums", "Bass", "Chords", "Arps", "Leads", "Pads"]
      and "waltz" in groups["Drums"] and "Bass/Walking" in groups["Bass"], str(list(groups)))
check("a file sent from a tab goes in its folder", ask("midi?name=Mine.mid&group=Leads", song.decode("latin1"), mine)[0] == 200)
time.sleep(1)
state = json.loads(ask("state", headers=mine)[1])
check("and plays from there", state["playing"] == "Leads/Mine" and state["transposes"], str(state["playing"]))
ask("command", "transpose 12", mine)
time.sleep(2)
state = json.loads(ask("state", headers=mine)[1])
check("transpose moves it up", state["transpose"] == 12 and any(n[1] == 84 for n in state["notes"]), str(state["notes"][-4:]))
ask("command", "groove waltz", mine)
time.sleep(1)
state = json.loads(ask("state", headers=mine)[1])
check("but leaves drums alone", not state["transposes"] and state["transpose"] == 12, str(state["transposes"]))
ask("command", "quit", mine)
out, _ = p.communicate(timeout=20)
r = next((x for x in events(out) if x.get("event") == "summary"), {})
check("the played note was heard", p.returncode == 0 and r.get("peak", 0) > 0.1, str(r))

print("live tests passed" if failures == 0 else f"{failures} live test(s) failed")
sys.exit(1 if failures else 0)
