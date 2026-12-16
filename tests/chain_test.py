"""Effects after the plugin (--then), what play remembers between runs, and the plugins' windows, on miniaudio's
null device.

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

APP, SYNTH, SYNTH2, GAIN = sys.argv[1:5]
failures = 0
MEMORY = tempfile.mkdtemp(prefix="jhl-memory-")
os.environ["JUCE_HOTLOAD_STATE_DIR"] = MEMORY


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
check("an effect costs no late blocks", r.get("late", 1) == 0 and r.get("blocks", 0) > 200, str(r))
fx = of(ev, "effect")
check("the effect is reported", len(fx) == 1 and fx[0]["info"]["id"] == "org.juce-hotload.test.gain"
      and fx[0]["state"] == "fresh", str(fx))

# Through two: a quarter.
forget()
rc, r, err, ev = play("--seconds", "1.5", "--then", GAIN, "--then", GAIN)
ratio = r.get("peak", 0) / base_peak if base_peak else 0
check("through two effects in turn", rc == 0 and abs(ratio - 0.25) < 0.02 and r.get("late", 1) == 0,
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
check("and skipped", rc == 0 and r.get("peak", 0) > 0.1 and r.get("late", 1) == 0, str(r))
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
check("a reload with an effect", rc == 0 and len(of(ev, "reloaded")) == 1 and r.get("late", 1) == 0,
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
check("closing them does not stop playing", r.get("late", 1) == 0 and r.get("peak", 0) > 0.1, str(r))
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

shutil.rmtree(work, ignore_errors=True)
shutil.rmtree(MEMORY, ignore_errors=True)
print("chain tests passed" if failures == 0 else f"{failures} chain test(s) failed")
sys.exit(1 if failures else 0)
