"""Draws the app's icon: uv run --with pillow python tools/make_icon.py window/icon.icns"""
import pathlib, subprocess, sys, tempfile
from PIL import Image, ImageDraw
S = 4; N = 1024 * S
def s(*v): return [x * S for x in v]
im = Image.new("RGBA", (N, N)); d = ImageDraw.Draw(im)
ink, card, mine = "#151514", "#ffffff", "#ffe600"
d.rounded_rectangle(s(100, 100, 924, 924), 185 * S, fill="#d9d9d5")
m = Image.new("L", (N, N)); ImageDraw.Draw(m).rounded_rectangle(s(100, 100, 924, 924), 185 * S, fill=255)
d.rectangle(s(100, 494, 924, 530), fill=ink)                                    # the wire
for x in (40, 824): d.rounded_rectangle(s(x, 392, x + 160, 632), 30 * S, fill=card, outline=ink, width=18 * S)
d.rounded_rectangle(s(282, 282, 742, 742), 60 * S, fill=mine, outline=ink, width=26 * S)
d.arc(s(392, 392, 632, 632), -50, 245, fill=ink, width=40 * S)                  # loaded again
d.polygon(s(520, 352, 640, 420, 528, 498), fill=ink)
out = Image.new("RGBA", (N, N)); out.paste(im, (0, 0), m); out = out.resize((1024, 1024), Image.LANCZOS)
with tempfile.TemporaryDirectory() as t:
    set_ = pathlib.Path(t, "icon.iconset"); set_.mkdir()
    for n in (16, 32, 128, 256, 512):
        for k in (1, 2): out.resize((n * k, n * k), Image.LANCZOS).save(set_ / f"icon_{n}x{n}{'@2x' if k == 2 else ''}.png")
    subprocess.run(["iconutil", "-c", "icns", set_, "-o", sys.argv[1]], check=True)
