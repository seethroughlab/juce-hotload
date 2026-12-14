"""The live audio path, on miniaudio's null device (no sound card needed).

usage: live_test.py <juce-hotload> <Test Sine.clap>
"""
import json
import os
import subprocess
import sys

APP, SYNTH = sys.argv[1], sys.argv[2]
failures = 0


def check(name, ok, detail=""):
    global failures
    print(("ok   " if ok else "FAIL ") + name + (f"  ({detail})" if detail else ""))
    if not ok:
        failures += 1


def play(*args, env=None, timeout=60):
    e = dict(os.environ)
    e.update(env or {})
    p = subprocess.run([APP, "play", SYNTH, "--null-device", "--json", *args], capture_output=True, text=True,
                       env=e, timeout=timeout)
    lines = [l for l in p.stdout.splitlines() if l.startswith("{")]
    return p.returncode, (json.loads(lines[-1]) if lines else {}), p.stderr


# 2 s at 48 kHz in 256-frame blocks is 375 blocks.
rc, r, err = play("--seconds", "2", "--pattern", "arp")
check("plays", rc == 0 and r.get("blocks", 0) > 300, f"rc {rc}, {r}, {err.strip()[-200:]}")
check("mostly on time", r.get("late", 999) <= r.get("blocks", 0) // 20, str(r))
check("makes sound", r.get("peak", 0) > 0.1, str(r))

rc, r, _ = play("--seconds", "1", "--pattern", "none")
check("silent with no notes", rc == 0 and r.get("peak", 1) < 1e-6, str(r))

# A plugin slower than real time: every block is late, the app keeps going and quits cleanly.
rc, r, err = play("--seconds", "1", env={"JHL_TEST_SLOW_MS": "20"})
check("slow plugin: late blocks, no hang", rc == 0 and r.get("late", 0) > 20, f"rc {rc}, {r}")

# A plugin that crashes: the app notices and says so.
rc, r, err = play("--seconds", "5", env={"JHL_TEST_CRASH_AFTER": "50"})
check("crash is reported", rc == 3 and r.get("crashed") is True and "stopped" in err, f"rc {rc}, {r}")

# A plugin that stops answering altogether is reported as hung, and the app still quits on time.
rc, r, err = play("--seconds", "5", env={"JHL_TEST_SLOW_MS": "10000"}, timeout=40)
check("hang is reported", rc == 0 and r.get("hung") is True and "not answered" in err, f"rc {rc}, {r}")

rc, _, err = play("--pattern", "nonsense")
check("unknown pattern refused", rc == 64, f"rc {rc}")

print("live tests passed" if failures == 0 else f"{failures} live test(s) failed")
sys.exit(1 if failures else 0)
