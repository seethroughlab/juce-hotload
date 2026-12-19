"""Drives juce-hotload-helper as the app will: one process per plugin, JSON lines over stdin/stdout.

usage: helper_test.py <helper> <sine.clap> [<a .vst3 to try as well>]
A VST3 can also be named by the JUCE_HOTLOAD_TEST_VST3 environment variable (CI has none).
"""
import base64
import json
import os
import struct
import subprocess
import sys
import tempfile

failures = 0


def check(cond, what):
    global failures
    if not cond:
        failures += 1
        print("FAIL:", what)
    else:
        print("ok:  ", what)


class Helper:
    def __init__(self, exe, env=None):
        e = dict(os.environ)
        e.update(env or {})
        self.p = subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=sys.stderr,
                                  text=True, bufsize=1, env=e)
        ready = self.read()
        assert ready.get("ready"), ready
        self.n = 0

    def read(self):
        line = self.p.stdout.readline()
        if not line:
            raise RuntimeError("the helper closed its output (exit %s)" % self.p.poll())
        return json.loads(line)

    def ask(self, **req):
        self.n += 1
        req["id"] = self.n
        self.p.stdin.write(json.dumps(req) + "\n")
        self.p.stdin.flush()
        r = self.read()
        while "event" in r and "id" not in r:   # sent unasked
            r = self.read()
        assert r.get("id") == self.n, r
        return r

    def close(self):
        self.ask(cmd="quit")
        return self.p.wait(timeout=30)


def test_clap(exe, clap):
    h = Helper(exe)
    r = h.ask(cmd="render")
    check(not r["ok"] and "no plugin" in r["error"], "render before load is refused")
    r = h.ask(cmd="load", path=clap)
    check(r["ok"], "CLAP loads: %s" % r.get("error", ""))
    info = r["info"]
    check(info["format"] == "CLAP" and info["id"] == "org.juce-hotload.test.sine", "CLAP info: format and id")
    check(info["instrument"] and info["outputs"] == 2 and info["inputs"] == 0, "CLAP info: instrument, stereo out")
    r = h.ask(cmd="load", path=clap)
    check(not r["ok"], "a second load is refused (one plugin per helper)")

    silent = h.ask(cmd="render", seconds=0.5)
    check(silent["ok"] and silent["peak"] == 0.0, "no notes, no sound")
    with tempfile.TemporaryDirectory() as d:
        wav = os.path.join(d, "out.wav")
        loud = h.ask(cmd="render", seconds=1.0, notes=[{"at": 0.1, "length": 0.5, "key": 69}], out=wav)
        check(loud["ok"] and 0.45 < loud["peak"] <= 0.5, "a note at gain 0.5 peaks near 0.5 (%.3f)" % loud["peak"])
        check(os.path.getsize(wav) == 44 + 48000 * 2 * 4, "the WAV holds 1 s of stereo float")

    s = h.ask(cmd="save_state")
    check(s["ok"] and s["bytes"] == 4, "state saves")
    gain = struct.unpack("<f", base64.b64decode(s["state"]))[0]
    check(abs(gain - 0.5) < 1e-6, "the saved state holds the gain")
    quieter = base64.b64encode(struct.pack("<f", 0.25)).decode()
    check(h.ask(cmd="load_state", state=quieter)["ok"], "state loads")
    r = h.ask(cmd="render", seconds=1.0, notes=[{"at": 0.1, "length": 0.5, "key": 69}])
    check(abs(r["peak"] - loud["peak"] / 2) < 0.01, "the loaded state changes the sound (%.3f)" % r["peak"])
    check(not h.ask(cmd="load_state", state="***")["ok"], "bad base64 is refused")
    check(h.close() == 0, "the helper exits cleanly")


def test_window(exe, clap):
    h = Helper(exe)
    h.ask(cmd="load", path=clap)
    r = h.ask(cmd="open_window")
    check(not r["ok"] and "no editor" in r["error"], "a plugin with no editor: no window (%s)" % r.get("error"))
    check(h.close() == 0, "the helper exits cleanly")

    # The test synth's editor (JHL_TEST_GUI) draws nothing, but the window is real.
    for mode in ("fixed", "resizable"):
        h = Helper(exe, env={"JHL_TEST_GUI": mode})
        h.ask(cmd="load", path=clap)
        r = h.ask(cmd="open_window", title="helper test", frame={"x": 220, "y": 240, "w": 400, "h": 260},
                  activate=False)
        check(r["ok"], "%s editor: a window opens (%s)" % (mode, r.get("error", "")))
        if r["ok"]:
            f = r["frame"]
            want = (400, 260) if mode == "resizable" else (320, 200)
            check(abs(f["x"] - 220) <= 2 and abs(f["y"] - 240) <= 2, "%s: at the frame's position (%s)" % (mode, f))
            check((f["w"], f["h"]) == want and r["resizable"] == (mode == "resizable"),
                  "%s: at %s x %s (%s)" % (mode, want[0], want[1], f))
            r = h.ask(cmd="window_frame")
            check(r["ok"] and r["open"] and r["frame"] == f, "%s: window_frame reports it" % mode)
            # Audio carries on while the window is open: render works offline too.
            r = h.ask(cmd="render", seconds=0.2, notes=[{"at": 0.0, "length": 0.1, "key": 69}])
            check(r["ok"] and r["peak"] > 0.1, "%s: the plugin plays with its window open" % mode)
            r = h.ask(cmd="close_window")
            check(r["ok"] and r["frame"] == f, "%s: close_window gives the last frame" % mode)
            r = h.ask(cmd="window_frame")
            check(r["ok"] and not r["open"], "%s: and it is closed" % mode)
        check(h.close() == 0, "the helper exits cleanly with a window")
    # Quitting with the window still open.
    h = Helper(exe, env={"JHL_TEST_GUI": "fixed"})
    h.ask(cmd="load", path=clap)
    h.ask(cmd="open_window", activate=False)
    check(h.close() == 0, "the helper quits with its window open")


def test_vst3(exe, vst3):
    h = Helper(exe)
    r = h.ask(cmd="load", path=vst3)
    check(r["ok"], "VST3 loads: %s" % r.get("error", ""))
    if not r["ok"]:
        h.close()
        return
    info = r["info"]
    print("      ", info)
    check(info["format"] == "VST3" and len(info["id"]) == 32, "VST3 info: format and class ID")
    notes = [{"at": 0.1, "length": 0.5, "key": 60}] if info["instrument"] else []
    r = h.ask(cmd="render", seconds=1.0, input="sine", notes=notes)
    check(r["ok"] and r["peak"] > 0.01, "VST3 makes sound (%.3f)" % r.get("peak", -1))
    s = h.ask(cmd="save_state")
    check(s["ok"] and s["bytes"] > 12, "VST3 state saves (%s bytes)" % s.get("bytes"))
    check(h.ask(cmd="load_state", state=s["state"])["ok"], "VST3 state loads back")
    r2 = h.ask(cmd="render", seconds=1.0, input="sine", notes=notes)
    check(abs(r2["peak"] - r["peak"]) < 0.05, "the same state sounds the same (%.3f, %.3f)" % (r["peak"], r2["peak"]))
    check(h.close() == 0, "the helper exits cleanly")


# Audio Units, loaded from a bundle without being installed: macOS's own, which every Mac (and CI) has.
APPLE_AU = "/System/Library/Components/CoreAudio.component"


def test_au(exe):
    h = Helper(exe)
    r = h.ask(cmd="describe", path=APPLE_AU)
    ids = [x["id"] for x in r.get("plugins", [])]
    check(r["ok"] and "aufx lpas appl" in ids and "aumu dls  appl" in ids, "AU: the bundle's units are listed")
    dls = next((x for x in r.get("plugins", []) if x["id"] == "aumu dls  appl"), {})
    check(dls.get("instrument") and dls.get("vendor") == "Apple", "AU: an instrument, its vendor from its name")

    h = Helper(exe)
    r = h.ask(cmd="load", path=APPLE_AU, plugin_id="aufx lpas appl")
    check(r["ok"], "AU effect loads: %s" % r.get("error", ""))
    info = r.get("info", {})
    check(info.get("format") == "AU" and info.get("inputs") == 2 and not info.get("instrument"), "AU effect info")
    out = h.ask(cmd="render", seconds=1.0, input="sine")
    check(out["ok"] and out["peak"] > 0.1, "AU effect passes its input (%.3f)" % out.get("peak", 0))
    saved = h.ask(cmd="save_state")
    check(saved["ok"] and saved["bytes"] > 0, "AU state saves")
    back = h.ask(cmd="load_state", state=saved.get("state", ""))
    check(back["ok"], "and loads again: %s" % back.get("error", ""))
    check(h.close() == 0, "AU helper exits cleanly")

    h = Helper(exe)
    r = h.ask(cmd="load", path=APPLE_AU, plugin_id="aumu dls  appl")
    check(r["ok"] and r["info"]["instrument"], "AU instrument loads: %s" % r.get("error", ""))
    quiet = h.ask(cmd="render", seconds=0.5)
    loud = h.ask(cmd="render", seconds=1.0, notes=[{"at": 0.1, "length": 0.5, "key": 60}])
    check(quiet["ok"] and loud["ok"] and loud["peak"] > 0.01 and loud["peak"] > 10 * quiet["peak"],
          "AU instrument plays a note (%.4f, silent %.4f)" % (loud.get("peak", 0), quiet.get("peak", 0)))
    check(h.close() == 0, "AU instrument helper exits cleanly")

    h = Helper(exe)
    r = h.ask(cmd="load", path=APPLE_AU, plugin_id="aufx none appl")
    check(not r["ok"] and "no Audio Unit" in r.get("error", ""), "AU: an id the bundle lacks is refused")
    h.p.kill()


def main():
    exe, clap = sys.argv[1], sys.argv[2]
    test_clap(exe, clap)
    test_window(exe, clap)
    if sys.platform == "darwin":
        test_au(exe)
    vst3 = sys.argv[3] if len(sys.argv) > 3 else os.environ.get("JUCE_HOTLOAD_TEST_VST3")
    if vst3:
        test_vst3(exe, vst3)
    else:
        print("skip: no VST3 named (JUCE_HOTLOAD_TEST_VST3)")
    if failures:
        print(failures, "check(s) failed")
        sys.exit(1)
    print("all helper checks passed")


if __name__ == "__main__":
    main()
