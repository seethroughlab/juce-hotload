"""Effects after the plugin (--then), the chain changed while it plays (commands on stdin), what play remembers
between runs, and the plugins' windows, on miniaudio's null device.

usage: chain_test.py <juce-hotload> <Test Sine.clap> <Test Sine v2.clap> <Test Gain.clap>
"""
import glob
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import urllib.request
import wave

APP, SYNTH, SYNTH2, GAIN = sys.argv[1:5]
failures = 0
MEMORY = tempfile.mkdtemp(prefix="jhl-memory-")
os.environ["JUCE_HOTLOAD_STATE_DIR"] = MEMORY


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


def play(*args, plugin=SYNTH, env=None, timeout=90, windows=False):
    e = dict(os.environ)
    e.update(env or {})
    cmd = [APP, "play", plugin, "--null-device", "--json", "--pattern", "chord", *args]
    if not windows:
        cmd.append("--no-window")
    p = subprocess.run(cmd, capture_output=True, text=True, env=e, timeout=timeout, stdin=subprocess.DEVNULL)
    ev = events(p.stdout)
    summary = next((x for x in reversed(ev) if x.get("event") == "summary"), {})
    return p.returncode, summary, p.stderr, ev


def of(ev, kind):
    return [x for x in ev if x.get("event") == kind]


def forget():
    for f in glob.glob(os.path.join(MEMORY, "*.json")):
        os.remove(f)


def memory_files():
    return glob.glob(os.path.join(MEMORY, "*.json"))


# The synth alone, for the level the effects are measured against: the same notes every run, so the same peak.
rc, base, err, _ = play("--seconds", "1.5")
base_peak = base.get("peak", 0)
check("the synth alone plays", rc == 0 and base_peak > 1.0, f"rc {rc}, {base}")

# Through one gain effect (0.5): half as loud, on time.
forget()
rc, r, err, ev = play("--seconds", "1.5", "--then", GAIN)
ratio = r.get("peak", 0) / base_peak if base_peak else 0
check("through an effect", rc == 0 and abs(ratio - 0.5) < 0.02, f"rc {rc}, ratio {ratio:.3f}, {err.strip()[-300:]}")
check("an effect costs no late blocks", r.get("late", 1) <= LATE_OK and r.get("blocks", 0) > 200, str(r))
fx = of(ev, "effect")
check("the effect is reported", len(fx) == 1 and fx[0]["info"]["id"] == "org.juce-hotload.test.gain"
      and fx[0]["state"] == "fresh", str(fx))

# Through two: a quarter.
forget()
rc, r, err, ev = play("--seconds", "1.5", "--then", GAIN, "--then", GAIN)
ratio = r.get("peak", 0) / base_peak if base_peak else 0
check("through two effects in turn", rc == 0 and abs(ratio - 0.25) < 0.02 and r.get("late", 1) <= LATE_OK,
      f"rc {rc}, ratio {ratio:.3f}, {r}")

# The effect's state is remembered and restored on the next run, matched by path and plugin ID.
forget()
rc, r, err, ev = play("--seconds", "1", "--then", GAIN, env={"JHL_TEST_GAIN_START": "0.25"})
files = memory_files()
check("a run remembers its effects", rc == 0 and len(files) == 1, str(files))
if files:
    with open(files[0]) as f:
        mem = json.load(f)
    entries = mem.get("effects", [])
    check("by path and plugin ID, with the state", len(entries) == 1 and entries[0].get("id") == "org.juce-hotload.test.gain"
          and entries[0].get("state") == "AACAPg==", str(entries))   # 0.25 as a little-endian float
rc, r, err, ev = play("--seconds", "1.5", "--then", GAIN)
fx = of(ev, "effect")
ratio = r.get("peak", 0) / base_peak if base_peak else 0
check("the next run restores it", rc == 0 and fx and fx[0]["state"] == "restored", str(fx))
check("and it is heard (gain 0.25)", abs(ratio - 0.25) < 0.02, f"ratio {ratio:.3f}")
# Another effect path, or a second copy of it, starts fresh; the remembered one is kept.
rc, r, err, ev = play("--seconds", "1", "--then", GAIN, "--then", GAIN)
fx = of(ev, "effect")
check("the same effect twice: the first restored, the second fresh",
      [x.get("state") for x in fx] == ["restored", "fresh"], str([x.get("state") for x in fx]))

# One that does not load is reported and skipped; the plugin plays on.
missing = os.path.join(MEMORY, "No Such Effect.clap")
rc, r, err, ev = play("--seconds", "1", "--then", missing, "--then", GAIN, env={"JHL_TEST_GAIN_START": "0.5"})
failed = of(ev, "effect_failed")
check("an effect that fails to load is reported", len(failed) == 1 and failed[0]["index"] == 1, str(failed))
check("and skipped", rc == 0 and r.get("peak", 0) > 0.1 and r.get("late", 1) <= LATE_OK, str(r))
rc, r, err, ev = play("--seconds", "1", "--then", SYNTH)
failed = of(ev, "effect_failed")
check("an instrument is not an effect", len(failed) == 1 and "not an effect" in failed[0].get("error", ""),
      str(failed))
check("and the plugin plays without it", rc == 0 and r.get("peak", 0) / base_peak > 0.95, str(r))

# One that crashes is reported and bypassed; the plugin plays on, at full level.
forget()
rc, r, err, ev = play("--seconds", "4", "--then", GAIN, env={"JHL_TEST_GAIN_CRASH_AFTER": "150"})
stats = of(ev, "stats")
check("an effect that crashes is reported", rc == 0 and len(of(ev, "effect_crashed")) == 1,
      f"rc {rc}, {[x.get('event') for x in ev]}")
check("and bypassed", bool(stats) and stats[-1].get("peak", 0) / base_peak > 0.95 and not r.get("crashed"),
      str([round(x.get("peak", 0), 3) for x in stats]))
check("the summary says so", r.get("effects") == [{"name": "Test Gain", "loaded": True, "bypassed": True}],
      str(r.get("effects")))

# One that hangs is reported and bypassed.
rc, r, err, ev = play("--seconds", "6", "--then", GAIN, env={"JHL_TEST_GAIN_SLOW_MS": "10000"}, timeout=60)
stats = of(ev, "stats")
check("an effect that hangs is reported", rc == 0 and len(of(ev, "effect_hung")) == 1,
      f"rc {rc}, {[x.get('event') for x in ev]}")
check("and bypassed", bool(stats) and stats[-1].get("peak", 0) / base_peak > 0.95, str([x.get("peak") for x in stats]))

# A slow effect makes late blocks (silence), as a slow plugin does.
rc, r, err, ev = play("--seconds", "1", "--then", GAIN, env={"JHL_TEST_GAIN_SLOW_MS": "20"})
check("a slow effect: late blocks, no hang", rc == 0 and r.get("late", 0) > 20, str(r))

# Effects are not reloaded with the plugin: one effect helper all along, its gain still heard after the reload.
work = tempfile.mkdtemp(prefix="jhl-chain-")
build = os.path.join(work, "Test Sine.clap")
shutil.copyfile(SYNTH, build)


def rebuild(src, after):
    time.sleep(after)
    tmp = build + ".tmp"
    shutil.copyfile(src, tmp)
    os.replace(tmp, build)


forget()
threading.Thread(target=rebuild, args=(SYNTH2, 2.5), daemon=True).start()
rc, r, err, ev = play("--seconds", "6", "--settle", "300", "--then", GAIN, plugin=build,
                      env={"JHL_TEST_GAIN_START": "0.25"})
stats = of(ev, "stats")
when = [(round(x.get("t", 0), 1), x.get("late")) for x in stats]   # each second's late blocks, and when it reloaded
check("a reload with an effect", rc == 0 and len(of(ev, "reloaded")) == 1 and r.get("late", 1) <= LATE_OK,
      f"{r}; late each second {when}; reloaded at {[round(x.get('t', 0), 2) for x in of(ev, 'reloaded')]}")
check("the effect is loaded once", len(of(ev, "effect")) == 1, str(of(ev, "effect")))
check("and is still heard after the reload", bool(stats) and abs(stats[-1].get("peak", 0) / base_peak - 0.25) < 0.02,
      str([round(x.get("peak", 0), 3) for x in stats]))

# Windows. The test plugins' editors (JHL_TEST_GUI) draw nothing, but the windows are real.
forget()
gui = {"JHL_TEST_GUI": "resizable"}
rc, r, err, ev = play("--seconds", "1.5", "--then", GAIN, windows=True, env=gui)
wins = of(ev, "window")
check("windows open for the plugin and the effect", rc == 0 and sorted(w["of"] for w in wins) == ["effect", "plugin"],
      f"rc {rc}, {wins}, {err.strip()[-300:]}")
check("closing them does not stop playing", r.get("late", 1) <= LATE_OK and r.get("peak", 0) > 0.1, str(r))
files = memory_files()
mem = json.load(open(files[0])) if files else {}
check("their frames are remembered", bool(mem.get("window")) and bool(mem.get("effects", [{}])[0].get("window")),
      json.dumps(mem)[:300])

# Next run: each window where it was remembered, at the remembered size (the editors can resize).
if files:
    mem["window"] = {"x": 200, "y": 220, "w": 420, "h": 260}
    mem["effects"][0]["window"] = {"x": 660, "y": 240, "w": 300, "h": 150}
    with open(files[0], "w") as f:
        json.dump(mem, f)


def near(a, b):
    return all(abs(a[k] - b[k]) <= 2 for k in ("x", "y", "w", "h"))


rc, r, err, ev = play("--seconds", "1.5", "--then", GAIN, windows=True, env=gui)
wins = {w["of"]: w["frame"] for w in of(ev, "window")}
check("the plugin's window opens at its remembered frame",
      "plugin" in wins and near(wins["plugin"], {"x": 200, "y": 220, "w": 420, "h": 260}), str(wins))
check("the effect's too", "effect" in wins and near(wins["effect"], {"x": 660, "y": 240, "w": 300, "h": 150}),
      str(wins))

# An editor of a fixed size opens at the remembered position, at its own size.
rc, r, err, ev = play("--seconds", "1", windows=True, env={"JHL_TEST_GUI": "fixed"})
wins = {w["of"]: w["frame"] for w in of(ev, "window")}
check("a fixed-size editor: remembered position, its own size",
      "plugin" in wins and near(wins["plugin"], {"x": 200, "y": 220, "w": 320, "h": 200}), str(wins))

# A reload opens the new build's window where the old one was.
shutil.copyfile(SYNTH, build)
forget()
threading.Thread(target=rebuild, args=(SYNTH2, 2.5), daemon=True).start()
rc, r, err, ev = play("--seconds", "5", "--settle", "300", plugin=build, windows=True, env=gui)
wins = [w["frame"] for w in of(ev, "window") if w["of"] == "plugin"]
check("a reload opens the new build's window", rc == 0 and len(of(ev, "reloaded")) == 1 and len(wins) == 2, str(wins))
if len(wins) == 2:
    check("where the old one was", near(wins[0], wins[1]), str(wins))

# --no-window: none.
rc, r, err, ev = play("--seconds", "1", "--then", GAIN, env=gui)
check("--no-window opens none", rc == 0 and not of(ev, "window"), str(of(ev, "window")))



# The chain changed while it plays, by commands typed on stdin. Each command is sent that many seconds after the
# plugin starts playing. Effects are found by name in JUCE_HOTLOAD_PLUGIN_PATH: a folder of copies of the fixtures.
PLUGINS = tempfile.mkdtemp(prefix="jhl-plugins-")
shutil.copyfile(GAIN, os.path.join(PLUGINS, "Test Gain.clap"))
shutil.copyfile(GAIN, os.path.join(PLUGINS, "Echo Gain.clap"))
shutil.copyfile(SYNTH, os.path.join(PLUGINS, "Test Sine.clap"))
shutil.copyfile(GAIN, os.path.join(PLUGINS, "Twin.clap"))
open(os.path.join(PLUGINS, "Twin.vst3"), "wb").write(b"not a plugin")   # the same name in both formats
TEST_GAIN = os.path.join(PLUGINS, "Test Gain.clap")


def live(commands, *args, plugin=SYNTH, env=None, seconds=5, timeout=90, windows=False):
    """Plays for `seconds`, typing each (at, line) of `commands` `at` seconds after it starts playing."""
    e = dict(os.environ)
    e["JUCE_HOTLOAD_PLUGIN_PATH"] = PLUGINS
    e.update(env or {})
    cmd = [APP, "play", plugin, "--null-device", "--json", "--pattern", "chord",
           "--seconds", str(seconds), *args]
    if not windows:
        cmd.append("--no-window")
    p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                         env=e)
    out, playing = [], threading.Event()

    def read():
        for line in p.stdout:
            out.append(line)
            if '"event":"playing"' in line:
                playing.set()

    def write():
        if not playing.wait(30):
            return
        t0 = time.monotonic()
        for at, line in commands:
            time.sleep(max(0.0, t0 + at - time.monotonic()))
            try:
                p.stdin.write(line + "\n")
                p.stdin.flush()
            except (BrokenPipeError, ValueError):
                return

    reader = threading.Thread(target=read, daemon=True)
    writer = threading.Thread(target=write, daemon=True)
    reader.start()
    writer.start()
    try:
        p.wait(timeout=timeout)
    except subprocess.TimeoutExpired:
        p.kill()
        p.wait()
    reader.join(5)
    err = p.stderr.read()
    ev = events("".join(out))
    summary = next((x for x in reversed(ev) if x.get("event") == "summary"), {})
    return p.returncode, summary, err, ev


def ratios(ev, after=0.0, before=1e9):
    """Each second's peak against the synth alone, for the seconds reported in (after, before]."""
    return [round(x.get("peak", 0) / base_peak, 3) for x in of(ev, "stats") if after < x.get("t", 0) <= before]


def near_all(values, want, tol=0.03):
    return bool(values) and all(abs(v - want) < tol for v in values)


def levels_after(ev, kind, nth=0, until=None, until_nth=0):
    """Each second's peak against the synth alone, from after the nth `kind` event to the until_nth `until` event, in
    the order the app printed them. Seconds are counted by the audio, which can fall behind the clock on a slow
    machine, so this is steadier than a time. The first second after the event is left out: part of it can be from
    before the change."""
    out, seen, started = [], {}, False
    for x in ev:
        k = x.get("event")
        n = seen.get(k, 0)
        seen[k] = n + 1
        if started and until and k == until and n == until_nth:
            break
        if not started and k == kind and n == nth:
            started = True
        elif started and k == "stats":
            out.append(round(x.get("peak", 0) / base_peak, 3))
    return out[1:]


def chains(ev):
    return [[os.path.basename(x["path"]) for x in c["effects"]] for c in of(ev, "chain")]


# The plugin's own settings are there the next time, unless it starts fresh. The gain is the plugin here: its state is
# its gain, which this variable sets.
forget()
TONE = ["--input", "sine"]
rc, r, err, ev = live([], *TONE, plugin=GAIN, env={"JHL_TEST_GAIN_START": "0.25"}, seconds=2)
low = r.get("peak", 0)
rc, r, err, ev = live([], *TONE, plugin=GAIN, seconds=2)
check("the plugin's settings come back", low > 0 and abs(r.get("peak", 0) / low - 1) < 0.05
      and len(of(ev, "settings_restored")) == 1, f"{low}, {r.get('peak')}")
rc, r, err, ev = live([], *TONE, "--fresh", plugin=GAIN, seconds=2)
check("--fresh starts without them", abs(r.get("peak", 0) / low - 2) < 0.1 and not of(ev, "settings_restored"), str(r))

# The beat chosen last is there the next time; --attached ends with whoever started it.
def beat(*args, say=(), plugin=SYNTH):
    p = subprocess.Popen([APP, "play", plugin, "--null-device", "--json", "--no-window", "--attached", *args],
                         stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    url = None
    for line in p.stdout:
        for x in events(line):
            url = x.get("url", url)
        if '"event":"playing"' in line:
            break
    time.sleep(0.7)
    for line in say:
        p.stdin.write(line + "\n")
        p.stdin.flush()
        time.sleep(0.7)
    base, _, token = url.partition("#")
    with urllib.request.urlopen(urllib.request.Request(base + "state", headers={"X-Hotload": token}), timeout=5) as r:
        state = json.loads(r.read())
    p.stdin.close()
    try:
        p.wait(timeout=15)
    except subprocess.TimeoutExpired:
        p.kill()
        return state, None
    return state, p.returncode


forget()
a, rc = beat()
check("nothing remembered: the chord", a["pattern"] == "chord" and rc == 0, f"{a['pattern']} {rc}")
a, rc = beat(say=["groove waltz", "tempo 90"])
b, rc2 = beat()
check("the beat comes back, with its tempo", rc == rc2 == 0 and b["pattern"] == "waltz" and abs(b["tempo"] - 90) < 0.01,
      f"{a['pattern']} {b['pattern']} {b['tempo']}")
beat(say=["groove none"])
b, rc = beat()
check("no beat is not remembered, the one before is", b["pattern"] == "waltz", b["pattern"])
b, rc = beat("--fresh")
check("--fresh starts without it", b["pattern"] == "chord", b["pattern"])
forget()

# What was heard can be saved, and there is a log.
forget()
rc, r, err, ev = live([(2.0, "save"), (2.2, "save 0.01"), (2.4, "save x"), (2.6, "groove waltz")], seconds=4)
saved = of(ev, "saved")
ok = len(saved) == 2 and 1.5 < saved[0]["seconds"] < 3.5 and 0.4 < saved[1]["seconds"] <= 0.61
check("save writes what was heard", ok and len(of(ev, "command_error")) == 1, str(saved) + str(of(ev, "command_error")))
if ok:
    with wave.open(saved[0]["file"]) as w:
        raw = w.readframes(w.getnframes())
        loud = max(abs(int.from_bytes(raw[i:i + 3], "little", signed=True)) for i in range(0, len(raw), 3)) / 8388607
        check("as a stereo WAV at full level", w.getnchannels() == 2 and w.getsampwidth() == 3
              and abs(loud - min(1.0, base_peak)) < 0.05, str(loud))
log = open(sorted(glob.glob(os.path.join(MEMORY, "logs", "*.log")))[-1]).read()
check("the log tells what happened", all(x in log for x in ("Playing ", "Saved the last", "waltz", "Ended: ")), log[-400:])
rc, r, err, ev = live([], seconds=11.5)
check("the end of a longer session is kept by itself", len(of(ev, "kept")) == 1 and os.path.getsize(of(ev, "kept")[0]["file"]) > 1e6,
      str(of(ev, "kept")))

# An instrument before an effect under development: it plays into it, is remembered, and comes out again.
forget()
rc, r, err, ev = live([(0.5, f"instrument {SYNTH}"), (3.4, "chain"), (3.6, "instrument off"), (3.8, "chain")],
                      plugin=GAIN, seconds=6)
check("an instrument plays into an effect (gain 0.5)", rc == 0 and near_all(ratios(ev, 2.0, 3.4), 0.5),
      f"rc {rc}, {ratios(ev)}, {err.strip()[-300:]}")
check("with no late blocks", r.get("late", 1) <= LATE_OK, str(r))
c = of(ev, "chain")
check("chain shows it, then not", len(c) == 2 and c[0]["instrument"]["path"] == SYNTH and c[1]["instrument"] is None, str(c))
rc, r, err, ev = live([(0.3, f"instrument {GAIN}"), (0.6, f"instrument {SYNTH}")], plugin=GAIN, seconds=2)
check("an effect is refused as the instrument", any("not an instrument" in x["error"] for x in of(ev, "command_error")),
      str(of(ev, "command_error")))
rc, r, err, ev = live([(0.3, "chain")], plugin=GAIN, seconds=2)
check("the instrument is there the next time", rc == 0 and len(of(ev, "instrument")) == 1
      and near_all(ratios(ev, 1.0), 0.5), f"{of(ev, 'instrument')}, {ratios(ev)}")
rc, r, err, ev = live([(0.3, f"instrument {SYNTH}")], seconds=1)
check("no instrument goes before an instrument", len(of(ev, "command_error")) == 1, str(of(ev, "command_error")))
forget()

# chain lists; add mid-play halves the level, remove restores it, neither costs a late block.
forget()
rc, r, err, ev = live([(0.5, "chain"), (1.0, "add test gain"), (3.5, "chain"), (4.0, "remove 1"), (4.1, "chain")],
                      seconds=7.5)
added = of(ev, "effect_added")
check("chain lists the effects (none yet)", chains(ev)[:1] == [[]], str(of(ev, "chain")))
check("add finds an effect by name and adds it", rc == 0 and len(added) == 1 and added[0]["index"] == 1
      and added[0]["path"] == TEST_GAIN, f"rc {rc}, {added}, {err.strip()[-300:]}")
check("chain lists it", len(chains(ev)) == 3 and chains(ev)[1] == ["Test Gain.clap"]
      and of(ev, "chain")[1]["effects"][0]["format"] == "CLAP", str(of(ev, "chain")))
check("it is heard at once (gain 0.5)", near_all(levels_after(ev, "effect_added", until="effect_removed"), 0.5),
      str(ratios(ev)))
check("remove takes it out", len(of(ev, "effect_removed")) == 1 and chains(ev)[2:] == [[]], str(chains(ev)))
check("and the level is back", near_all(levels_after(ev, "effect_removed"), 1.0), str(ratios(ev)))
check("adding and removing cost no late blocks", r.get("late", 1) <= LATE_OK and r.get("blocks", 0) > 900, str(r))

# bypass toggles, with no late blocks.
forget()
rc, r, err, ev = live([(1.0, "bypass 1"), (4.0, "bypass 1")], "--then", GAIN, seconds=7.5)
byp = [x.get("bypassed") for x in of(ev, "effect_bypass")]
check("bypass toggles", byp == [True, False], str(of(ev, "effect_bypass")))
check("bypassed, it is not heard", near_all(levels_after(ev, "effect_bypass", 0, "effect_bypass", 1), 1.0),
      str(ratios(ev)))
check("on again, it is", near_all(levels_after(ev, "effect_bypass", 1), 0.5), str(ratios(ev)))
check("bypassing costs no late blocks", r.get("late", 1) <= LATE_OK, str(r))

# move reorders; add POS puts it there.
forget()
rc, r, err, ev = live([(0.5, "add echo gain"), (1.0, "add 1 test gain"), (1.5, "chain"), (2.0, "move 1 2"),
                       (2.5, "chain"), (3.0, "move 2 1"), (3.5, "chain")], seconds=6.5)
check("add POS NAME adds it there", chains(ev)[:1] == [["Test Gain.clap", "Echo Gain.clap"]], str(chains(ev)))
check("move reorders", chains(ev)[1:] == [["Echo Gain.clap", "Test Gain.clap"], ["Test Gain.clap", "Echo Gain.clap"]],
      str(chains(ev)))
check("both are heard (a quarter)", near_all(levels_after(ev, "effect_added", 1), 0.25), str(ratios(ev)))
check("moving costs no late blocks", r.get("late", 1) <= LATE_OK, str(r))

# Names that do not do: unknown, ambiguous, an instrument; the chain stays as it was.
forget()
rc, r, err, ev = live([(0.5, "add no such thing"), (0.8, "add gain"), (1.1, "add sine"), (1.4, "add twin"),
                       (1.7, "remove 3"), (1.9, "bogus"), (2.1, "chain")], "--then", GAIN, seconds=3)
errs = of(ev, "command_error")
check("six commands refused", len(errs) == 6, str(errs))
if len(errs) == 6:
    check("an unknown name is an error", "No installed effect matches" in errs[0]["error"], str(errs[0]))
    check("an ambiguous one lists the matches",
          sorted(os.path.basename(m) for m in errs[1].get("matches", [])) == ["Echo Gain.clap", "Test Gain.clap"],
          str(errs[1]))
    check("an instrument is refused", "not an effect" in errs[2]["error"], str(errs[2]))
    check("the same name in both formats: the VST3", "Twin.vst3" in errs[3]["error"], str(errs[3]))
    check("a number not in the chain", "no effect 3" in errs[4]["error"], str(errs[4]))
    check("an unknown command", "No command bogus" in errs[5]["error"], str(errs[5]))
check("nothing changed", chains(ev) == [[os.path.basename(GAIN)]] and not of(ev, "effect_added"), str(chains(ev)))
check("and it played on time", rc == 0 and r.get("late", 1) <= LATE_OK, str(r))

# The next run with no --then starts with the chain as it was left: order, bypass, state.
forget()
rc, r, err, ev = live([(0.5, "add test gain"), (1.0, "add echo gain"), (1.5, "bypass 2")], seconds=2.5,
                      env={"JHL_TEST_GAIN_START": "0.25"})
check("a run with chain changes", rc == 0 and len(of(ev, "effect_added")) == 2, str(of(ev, "effect_added")))
rc, r, err, ev = live([(0.5, "chain")], seconds=3)
fx = of(ev, "effect")
check("the next run restores the chain", [os.path.basename(x["path"]) for x in fx] == ["Test Gain.clap",
      "Echo Gain.clap"] and all(x.get("from") == "memory" and x["state"] == "restored" for x in fx), str(fx))
check("with its bypass", [x["bypassed"] for x in of(ev, "chain")[0]["effects"]] == [False, True] if of(ev, "chain")
      else False, str(of(ev, "chain")))
check("and its state (gain 0.25)", near_all(ratios(ev, 1.2), 0.25), str(ratios(ev)))
# --then replaces it.
rc, r, err, ev = live([(0.5, "chain")], "--then", GAIN, seconds=3)
check("--then replaces the remembered chain", chains(ev) == [[os.path.basename(GAIN)]], str(chains(ev)))
check("and is heard alone (gain 0.5)", near_all(ratios(ev, 1.2), 0.5), str(ratios(ev)))
rc, r, err, ev = live([(0.5, "chain")], seconds=1.5)
check("which is remembered in turn", chains(ev) == [[os.path.basename(GAIN)]], str(chains(ev)))
# All removed: the next run starts with none.
rc, r, err, ev = live([(0.3, "remove 1")], seconds=1)
rc, r, err, ev = live([(0.5, "chain")], seconds=1.5)
check("an empty chain is remembered too", chains(ev) == [[]] and not of(ev, "effect"), str(chains(ev)))

# Chain changes during and after a reload: the plugin is swapped, the chain carries on.
shutil.copyfile(SYNTH, build)
forget()
threading.Thread(target=rebuild, args=(SYNTH2, 2.5), daemon=True).start()
rc, r, err, ev = live([(2.6, "add test gain"), (3.0, "add echo gain"), (4.5, "remove 2"), (5.0, "chain")],
                      "--settle", "300", plugin=build, seconds=7)
check("a reload while the chain changes", rc == 0 and len(of(ev, "reloaded")) == 1 and len(of(ev, "effect_added")) == 2
      and len(of(ev, "effect_removed")) == 1, f"rc {rc}, {[x.get('event') for x in ev]}")
check("no late blocks", r.get("late", 1) <= LATE_OK, f"{r}; late each second {[(x['t'], x['late']) for x in of(ev, 'stats')]}")
check("the chain after it", chains(ev) == [["Test Gain.clap"]], str(chains(ev)))
check("is heard after it", near_all(ratios(ev, 6.0), 0.5), str(ratios(ev)))

# More adds and removes than there are slots: each removed effect's slot (and helper) is let go of.
forget()
rc, r, err, ev = live([(0.5, "add test gain\nremove 1\n" * 10 + "chain")], seconds=6)
check("ten effects added and removed in turn", len(of(ev, "effect_added")) == 10 and len(of(ev, "effect_removed")) == 10
      and chains(ev) == [[]], str(of(ev, "command_error")))
check("with no late blocks", rc == 0 and r.get("late", 1) <= LATE_OK, str(r))
# And no more than eight at once.
forget()
rc, r, err, ev = live([(0.5, "add test gain\n" * 9 + "chain")], seconds=4)
check("a ninth effect is refused", len(of(ev, "effect_added")) == 8 and len(of(ev, "command_error")) == 1
      and [len(c) for c in chains(ev)] == [8], str(of(ev, "command_error")))

# One bypassed for longer than the hang limit (3 s) is not taken for hung when it is on again. Several, on again
# in one go, so the check comes right after the last.
forget()
rc, r, err, ev = live([(0.5, "bypass 1\nbypass 2\nbypass 3"), (4.5, "bypass 1\nbypass 2\nbypass 3")],
                      "--then", GAIN, "--then", GAIN, "--then", GAIN, seconds=7)
check("on again after a long bypass, not taken for hung", len(of(ev, "effect_bypass")) == 6
      and not of(ev, "effect_hung") and near_all(ratios(ev, 5.8), 0.125), f"{of(ev, 'effect_hung')}, {ratios(ev)}")

# open N opens one effect's window again, or brings it to the front.
forget()
rc, r, err, ev = live([(0.8, "open 1"), (1.2, "open 4")], "--then", GAIN, seconds=2, windows=True, env=gui)
check("open N", len([w for w in of(ev, "window") if w["of"] == "effect"]) == 2
      and [x["error"] for x in of(ev, "command_error")] == ["no effect 4"], str(of(ev, "window")))

# input: what an effect hears, changed while it plays. Live opens the device again with its input (the null
# device's input is silence), and anything else closes it again.
forget()
rc, r, err, ev = live([(0.5, "input sine"), (2.0, "input live"), (4.0, "input noise"), (4.5, "input bogus")],
                      plugin=GAIN, seconds=6.5)
# Each second's peak, in order: the seconds a slow machine reports can shift, so the order is what is checked.
peaks = [x.get("peak", 0) for x in of(ev, "stats")]
sine = next((i for i, v in enumerate(peaks) if abs(v - 0.125) < 0.01), None)
quiet = next((i for i, v in enumerate(peaks) if sine is not None and i > sine and v < 1e-4), None)
check("input changes what an effect hears", [x["source"] for x in of(ev, "input")] == ["sine", "live", "noise"]
      and [x["command"] for x in of(ev, "command_error")] == ["input bogus"], f"{of(ev, 'input')} {of(ev, 'command_error')}")
check("sine, then the input's silence, then noise", sine is not None and quiet is not None and bool(peaks)
      and 0.05 < peaks[-1] < 0.15, str(peaks))
check("and the device opened again without a hitch", rc == 0 and r.get("late", 999) <= LATE_OK, str(r))

# quit (or q) ends play as Ctrl-C does, with the summary.
t0 = time.monotonic()
rc, r, err, ev = live([(0.5, "help"), (1.0, "q")], seconds=60)
check("help lists the commands", bool(of(ev, "help")) and any("quit" in c for c in of(ev, "help")[0]["commands"]),
      str(of(ev, "help")))
check("q stops playing, with the summary", rc == 0 and bool(r) and time.monotonic() - t0 < 15,
      f"rc {rc}, {time.monotonic() - t0:.1f} s, {r}")
shutil.rmtree(PLUGINS, ignore_errors=True)

shutil.rmtree(work, ignore_errors=True)
shutil.rmtree(MEMORY, ignore_errors=True)
print("chain tests passed" if failures == 0 else f"{failures} chain test(s) failed")
sys.exit(1 if failures else 0)
