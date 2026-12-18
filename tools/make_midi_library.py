#!/usr/bin/env python3
"""Writes a MIDI library for juce-hotload: <Instrument>/<Genre>/<Pattern>.mid.

Six instruments (Drums, Bass, Chords, Arps, Leads, Pads) by fourteen genres, five patterns each: 420 short loops,
written from rules here (scales, chord progressions, rhythms), not copied from anything. Drums use only the eight
core General MIDI notes juce-hotload's grooves use (36 kick, 38 snare, 39 clap, 42 closed hat, 46 open hat, 45 tom,
49 crash, 51 ride), on channel 10; everything else is on channel 1.

    uv run tools/make_midi_library.py                # into ~/Music/juce-hotload/MIDI
    uv run tools/make_midi_library.py --out DIR      # somewhere else
    uv run tools/make_midi_library.py --force        # rewrite files that are there already

A file that is there already is left alone unless --force is given. Standard library only.
"""

from __future__ import annotations

import argparse
import random
import struct
import sys
from pathlib import Path

PPQ = 480

MODES = {
    "major": [0, 2, 4, 5, 7, 9, 11],
    "minor": [0, 2, 3, 5, 7, 8, 10],
    "dorian": [0, 2, 3, 5, 7, 9, 10],
    "phrygian": [0, 1, 3, 5, 7, 8, 10],
    "lydian": [0, 2, 4, 6, 7, 9, 11],
    "mixolydian": [0, 2, 4, 5, 7, 9, 10],
    "harmonic minor": [0, 2, 3, 5, 7, 8, 11],
}
NAMES = ["C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"]
PC = {n: i for i, n in enumerate(NAMES)}
STACKS = {
    "triad": [0, 2, 4],
    "seventh": [0, 2, 4, 6],
    "ninth": [0, 2, 4, 6, 8],
    "add9": [0, 2, 4, 8],
    "sus2": [0, 1, 4],
}

# ---------------------------------------------------------------------------------------------------------------
# The genres. progs: (mode, scale degrees from 0, bars per chord). Each of a genre's five patterns per instrument
# takes the next progression, key and tempo in turn, so the five differ in more than their rhythm.

PADS = ["Held", "Open voicing", "Swelling", "Re-struck", "Drone and motion"]

GENRES: dict[str, dict] = {
    "Rock": dict(
        tempos=[126, 120, 132, 116, 138], swing=("16", 0.5), ext="triad", keys=["E", "A", "D", "G", "C"],
        progs=[("minor", [0, 5, 2, 6], 1), ("major", [0, 4, 5, 3], 1), ("mixolydian", [0, 6, 3, 0], 1),
               ("major", [0, 3, 4, 3], 1)],
        drums=[("Backbeat", {"K": "x.......x.x.....", "S": "....X.......X...", "H": "x.x.x.x.x.x.x.x."}),
               ("Driving", {"K": "x.x...x.x.x...x.", "S": "....X.......X...", "H": "xxxxxxxxxxxxxxxx"}),
               ("Ride and crash", {"X": "x...............", "R": "x.x.x.x.x.x.x.x.", "K": "x.....x.x.......",
                                   "S": "....X.......X..."})],
        bass=["Root eighths", "Gallop", "Root and fifth", "Octaves", "Syncopated"],
        chords=["Pulse eighths", "Held", "Pushes", "Strum", "Quarter notes"],
        arps=["Up eighths", "Broken", "Octave pluck", "Up and down", "Down"],
        leads=["Riff", "Hook", "Long tones", "Call and answer", "Runs"], pentatonic=True),
    "Pop": dict(
        tempos=[108, 100, 116, 104, 112], swing=("16", 0.5), ext="add9", keys=["C", "G", "D", "F", "Bb"],
        progs=[("major", [0, 4, 5, 3], 1), ("major", [5, 3, 0, 4], 1), ("major", [0, 5, 3, 4], 1),
               ("major", [3, 0, 4, 5], 1)],
        drums=[("Offbeat hats", {"K": "x.......x.x.....", "C": "....x.......x...", "H": "..x...x...x...x."}),
               ("Clap and snare", {"K": "x..x....x..x....", "S": "....x.......x...", "C": "....x.......x...",
                                   "H": "x.x.x.x.x.x.x.x."}),
               ("Dance pop", {"K": "x...x...x...x...", "C": "....x.......x...", "O": "..x...x...x...x."})],
        bass=["Root eighths", "Octaves", "Syncopated", "Dotted", "Root and fifth"],
        chords=["Pulse eighths", "Pushes", "Held", "Strum", "Offbeat stabs"],
        arps=["Up 16ths", "Up and down", "Broken", "Pinging", "Octave pluck"],
        leads=["Hook", "Call and answer", "Syncopated", "Long tones", "Riff"]),
    "Hip hop": dict(
        tempos=[90, 86, 94, 88, 92], swing=("16", 0.58), ext="seventh", keys=["C", "F", "G", "Eb", "A"],
        progs=[("minor", [0, 5], 2), ("dorian", [0, 3], 1), ("minor", [0, 3, 6, 2], 1),
               ("harmonic minor", [0, 5, 4, 0], 1)],
        drums=[("Boom bap", {"K": "x......x.x......", "S": "....X.......X...", "H": "x.x.x.x.x.x.x.x."}),
               ("Laid back", {"K": "x.........x..x..", "S": "....X.......X..g", "H": "x.x.x.x.x.x.x.x."}),
               ("Head nod", {"K": "x..x......x.....", "S": "....X..g....X...", "H": "xxxxxxxxxxxxxxxx"})],
        bass=["Held", "Syncopated", "808", "Root and fifth", "Dotted"],
        chords=["Held", "Rhodes comp", "Offbeat stabs", "Pushes", "Quarter notes"],
        arps=["Up eighths", "Triplets", "Down", "Broken", "Random"],
        leads=["Sparse", "Hook", "Call and answer", "Long tones", "Syncopated"], pentatonic=True),
    "Lo-fi": dict(
        tempos=[78, 72, 84, 76, 80], swing=("16", 0.62), ext="ninth", keys=["F", "D", "Bb", "G", "Eb"],
        progs=[("major", [1, 4, 0, 5], 1), ("major", [3, 2, 1, 0], 1), ("dorian", [0, 3], 2),
               ("major", [3, 4, 2, 5], 1)],
        drums=[("Dusty", {"K": "x......x..x.....", "S": "....x.......x...", "H": "x.x.x.xgx.x.x.x."}),
               ("Rim and kick", {"K": "x.........x.....", "S": "....g..g....x..g", "H": "x.x.x.x.x.x.x.x."}),
               ("Lazy ride", {"K": "x.....x...x.....", "S": "....x.......x...", "R": "x.x.x.x.x.x.x.x."})],
        bass=["Held", "Walking", "Syncopated", "Root and fifth", "Dotted"],
        chords=["Rhodes comp", "Held", "Strum", "Pushes", "Charleston"],
        arps=["Triplets", "Up eighths", "Broken", "Random", "Down"],
        leads=["Sparse", "Long tones", "Call and answer", "Hook", "Syncopated"], pentatonic=True),
    "Downtempo": dict(
        tempos=[94, 90, 98, 92, 96], swing=("16", 0.55), ext="seventh", keys=["A", "D", "E", "C", "F#"],
        progs=[("minor", [0, 6, 5, 4], 1), ("dorian", [0, 3, 0, 6], 1), ("phrygian", [0, 1], 2),
               ("minor", [0, 2, 5, 6], 1)],
        drums=[("Trip", {"K": "x......x..x.....", "S": "....X.......X...", "H": "x.xgx.xgx.xgx.xg"}),
               ("Sparse", {"K": "x.........x.....", "S": "........X.......", "H": "x...x...x...x..."}),
               ("Broken", {"K": "x..x...x..x.....", "S": "....X..g.g..X...", "H": "x.x.x.x.x.x.x.x."})],
        bass=["Held", "Dotted", "Syncopated", "Reese", "Root and fifth"],
        chords=["Held", "Rhodes comp", "Offbeat stabs", "Strum", "Gate sixteenths"],
        arps=["Up 16ths", "Wide", "Pinging", "Triplets", "Random"],
        leads=["Long tones", "Sparse", "Call and answer", "Hook", "Syncopated"]),
    "Ambient": dict(
        tempos=[70, 64, 76, 60, 72], swing=("16", 0.5), ext="add9", keys=["D", "F", "A", "E", "C"],
        progs=[("lydian", [0, 1], 2), ("major", [3, 0], 2), ("minor", [0, 5], 2), ("major", [0, 2, 3, 0], 2)],
        drums=[("Heartbeat", {"K": "x..x............", "H": "........x......."}),
               ("Distant", {"K": "x...............", "T": "..........x.....", "R": "x...x...x...x..."}),
               ("Brushes", {"S": "g.g.g.g.g.g.g.g.", "K": "x.......x.......", "H": "....x.......x..."})],
        bass=["Held", "Sub drone", "Slow fifths", "Dotted", "Sub drone"],
        chords=["Held", "Strum", "Swelling", "Quarter notes", "Re-struck"],
        arps=["Wide", "Up eighths", "Random", "Triplets", "Down"],
        leads=["Long tones", "Sparse", "Long tones", "Call and answer", "Sparse"]),
    "House": dict(
        tempos=[124, 122, 126, 120, 125], swing=("16", 0.54), ext="ninth", keys=["F", "A", "C", "G", "D"],
        progs=[("dorian", [0, 3], 1), ("minor", [0, 6, 5, 6], 1), ("major", [1, 4], 1), ("minor", [0, 5, 2, 6], 1)],
        drums=[("Four on the floor", {"K": "x...x...x...x...", "C": "....x.......x...", "O": "..x...x...x...x."}),
               ("Shuffled hats", {"K": "x...x...x...x...", "C": "....x.......x...", "H": "xxxxxxxxxxxxxxxx"}),
               ("Deep", {"K": "x...x...x...x...", "S": "....g..g....g...", "O": "..x...x...x...x.",
                         "H": "x...x...x...x..."})],
        bass=["Offbeat", "Syncopated", "Octaves", "Rolling sixteenths", "Funk"],
        chords=["House stab", "Offbeat stabs", "Held", "Pushes", "Gate sixteenths"],
        arps=["Up 16ths", "Pinging", "Octave pluck", "Broken", "Random"],
        leads=["Riff", "Hook", "Syncopated", "Call and answer", "Long tones"]),
    "Techno": dict(
        tempos=[130, 128, 134, 132, 136], swing=("16", 0.5), ext="triad", keys=["A", "F", "D", "G", "E"],
        progs=[("phrygian", [0, 1], 2), ("minor", [0], 4), ("dorian", [0, 6], 2), ("minor", [0, 0, 5, 6], 1)],
        drums=[("Pounding", {"K": "x...x...x...x...", "H": "..x...x...x...x.", "C": "....x.......x..."}),
               ("Rolling", {"K": "x...x...x...x...", "H": "xxxxxxxxxxxxxxxx", "O": "..x...x...x...x.",
                            "T": "...x......x....."}),
               ("Minimal", {"K": "x...x...x...x...", "R": "..x...x...x...x.", "S": "......g.......g."})],
        bass=["Rolling sixteenths", "Offbeat", "Held", "Dotted", "Syncopated"],
        chords=["Offbeat stabs", "Gate sixteenths", "Held", "House stab", "Pushes"],
        arps=["Up 16ths", "Pinging", "Random", "Octave pluck", "Down"],
        leads=["Riff", "Syncopated", "Sparse", "Hook", "Long tones"]),
    "Drum and bass": dict(
        tempos=[174, 172, 176, 170, 174], swing=("16", 0.5), ext="seventh", keys=["F", "D", "G", "E", "C"],
        progs=[("minor", [0, 5, 2, 6], 2), ("dorian", [0, 3], 2), ("minor", [0, 6, 5, 5], 2),
               ("minor", [5, 6, 0, 0], 2)],
        drums=[("Two-step", {"K": "x.........x.....", "S": "....X.......X...", "H": "x.x.x.x.x.x.x.x."}),
               ("Chopped break", {"K": "x.x.......xx....", "S": "....X..g.g..X..g", "H": "x.x.x.x.x.x.x.x."}),
               ("Liquid", {"K": "x.........x.....", "S": "....X.......X...", "R": "x.x.x.x.x.x.x.x.",
                           "O": "..............x."})],
        bass=["Reese", "Held", "Syncopated", "Octaves", "Rolling sixteenths"],
        chords=["Held", "Offbeat stabs", "Strum", "Pushes", "Rhodes comp"],
        arps=["Up 16ths", "Wide", "Up and down", "Random", "Pinging"],
        leads=["Long tones", "Hook", "Runs", "Call and answer", "Sparse"]),
    "Funk": dict(
        tempos=[104, 100, 108, 98, 112], swing=("16", 0.54), ext="ninth", keys=["E", "A", "D", "G", "C"],
        progs=[("dorian", [0, 3], 1), ("mixolydian", [0, 6, 3, 0], 1), ("minor", [0, 3], 1),
               ("dorian", [0, 0, 3, 4], 1)],
        drums=[("Syncopated", {"K": "x..x..x...x..x..", "S": "....X..g.g..X..g", "H": "xxxxxxxxxxxxxxxx"}),
               ("Ghost notes", {"K": "x.......x.x.....", "S": "g.g.X.gg.g.gX.g.", "H": "x.x.x.x.x.x.x.x."}),
               ("Open hat", {"K": "x..x......x.....", "S": "....X.......X...", "H": "x.x.x.x.x.x.x...",
                             "O": "..............x."})],
        bass=["Funk", "Syncopated", "Octaves", "Walking", "Funk"],
        chords=["Offbeat stabs", "Pushes", "Gate sixteenths", "House stab", "Charleston"],
        arps=["Broken", "Up 16ths", "Pinging", "Up and down", "Octave pluck"],
        leads=["Riff", "Syncopated", "Call and answer", "Hook", "Runs"], pentatonic=True),
    "Jazz": dict(
        tempos=[132, 120, 144, 112, 156], swing=("8", 0.66), ext="seventh", keys=["Bb", "F", "Eb", "C", "G"],
        progs=[("major", [1, 4, 0, 0], 1), ("major", [0, 5, 1, 4], 1), ("harmonic minor", [1, 4, 0, 0], 1),
               ("major", [2, 5, 1, 4], 1)],
        drums=[("Ride swing", {"R": "x...x.x.x...x.x.", "H": "....x.......x...", "K": "g...g...g...g..."}),
               ("Two feel", {"R": "x...x.x.x...x.x.", "H": "....x.......x...", "K": "x.......x.......",
                             "S": "......g.......g."}),
               ("Brush ballad", {"S": "g.g.g.g.g.g.g.g.", "H": "....x.......x...", "K": "x.......x......."})],
        bass=["Walking", "Walking", "Slow fifths", "Walking", "Held"],
        chords=["Charleston", "Rhodes comp", "Held", "Quarter notes", "Pushes"],
        arps=["Triplets", "Up eighths", "Broken", "Down", "Up and down"],
        leads=["Call and answer", "Runs", "Long tones", "Syncopated", "Hook"]),
    "Synthwave": dict(
        tempos=[108, 100, 116, 104, 118], swing=("16", 0.5), ext="add9", keys=["A", "E", "F#", "D", "C"],
        progs=[("minor", [0, 5, 2, 6], 1), ("minor", [5, 6, 0, 0], 1), ("major", [0, 4, 5, 3], 1),
               ("minor", [0, 6, 5, 6], 1)],
        drums=[("Gated", {"K": "x.......x.x.....", "S": "....X.......X...", "H": "x.x.x.x.x.x.x.x."}),
               ("Night drive", {"K": "x...x...x...x...", "S": "....X.......X...", "O": "..x...x...x...x."}),
               ("Tom run", {"K": "x.......x.......", "S": "....X.......X...", "T": "..........x.x.x.",
                            "H": "x.x.x.x.x.x.x.x."})],
        bass=["Octaves", "Root eighths", "Dotted", "Rolling sixteenths", "Gallop"],
        chords=["Held", "Pulse eighths", "Gate sixteenths", "Pushes", "Strum"],
        arps=["Up 16ths", "Up and down", "Octave pluck", "Wide", "Down"],
        leads=["Hook", "Long tones", "Runs", "Call and answer", "Riff"]),
    "Reggae": dict(
        tempos=[76, 72, 80, 70, 84], swing=("16", 0.55), ext="triad", keys=["G", "A", "D", "C", "E"],
        progs=[("major", [0, 3, 4, 3], 1), ("major", [0, 3], 1), ("minor", [0, 6], 1), ("major", [0, 5, 3, 4], 1)],
        drums=[("One drop", {"K": "........x.......", "S": "........x.......", "H": "x.x.x.x.x.x.x.x."}),
               ("Rockers", {"K": "x...x...x...x...", "S": "........x.......", "H": "..x...x...x...x."}),
               ("Steppers", {"K": "x...x...x...x...", "S": "....g.......x...", "O": "..x...x...x...x."})],
        bass=["One drop", "One drop", "Syncopated", "Root and fifth", "Held"],
        chords=["Skank", "Double skank", "Offbeat stabs", "Held", "Pushes"],
        arps=["Up eighths", "Broken", "Triplets", "Down", "Octave pluck"],
        leads=["Call and answer", "Sparse", "Hook", "Syncopated", "Long tones"], pentatonic=True),
    "Trap": dict(
        tempos=[140, 136, 144, 130, 150], swing=("16", 0.5), ext="triad", keys=["C", "F", "G", "D", "B"],
        progs=[("minor", [0, 5], 2), ("harmonic minor", [0, 5, 4, 0], 1), ("phrygian", [0, 1], 2),
               ("minor", [0, 3, 5, 4], 1)],
        drums=[("Half-time", {"K": "x......x..x.....", "C": "........X.......", "H": "xxxxxxrxxxxxtxxx"}),
               ("Bouncy", {"K": "x..x......x..x..", "C": "........X.......", "H": "x.x.x.r.x.x.t.x."}),
               ("Sparse 808", {"K": "x.........x.....", "C": "........X.......", "H": "x.x.x.x.xrxrx.x."})],
        bass=["808", "808", "Held", "Syncopated", "Dotted"],
        chords=["Held", "Quarter notes", "Swelling", "Pushes", "Rhodes comp"],
        arps=["Triplets", "Up 16ths", "Pinging", "Random", "Down"],
        leads=["Sparse", "Hook", "Riff", "Long tones", "Call and answer"], pentatonic=True),
}

DRUM_NOTES = {"K": 36, "S": 38, "C": 39, "H": 42, "O": 46, "T": 45, "X": 49, "R": 51}

# ---------------------------------------------------------------------------------------------------------------
# A standard MIDI file, format 0.


def varlen(v: int) -> bytes:
    out = [v & 0x7F]
    v >>= 7
    while v:
        out.append((v & 0x7F) | 0x80)
        v >>= 7
    return bytes(reversed(out))


def midi_bytes(name: str, tempo: float, channel: int, notes: list[tuple[float, float, int, int]]) -> bytes:
    """notes: (beat, length in beats, key, velocity)."""
    events = []   # (tick, order, bytes): note-offs (0) before note-ons (1) at the same tick
    # No two notes on one key may overlap: a note ends where the next on its key starts.
    by_key: dict[int, list] = {}
    for n in sorted(notes):
        by_key.setdefault(n[2], []).append(list(n))
    for key, ns in by_key.items():
        for a, b in zip(ns, ns[1:]):
            a[1] = min(a[1], b[0] - a[0])
        for beat, length, k, vel in ns:
            on = round(beat * PPQ)
            off = max(on + 10, round((beat + length) * PPQ))
            vel = max(1, min(127, int(vel)))
            events.append((on, 1, bytes([0x90 | (channel - 1), k, vel])))
            events.append((off, 0, bytes([0x80 | (channel - 1), k, 0])))
    events.sort(key=lambda e: (e[0], e[1]))
    us = round(60e6 / tempo)
    track = b"\x00\xff\x03" + varlen(len(name.encode())) + name.encode()
    track += b"\x00\xff\x51\x03" + us.to_bytes(3, "big")
    track += b"\x00\xff\x58\x04\x04\x02\x18\x08"
    at = 0
    for tick, _, data in events:
        track += varlen(tick - at) + data
        at = tick
    track += b"\x00\xff\x2f\x00"
    return b"MThd" + struct.pack(">IHHH", 6, 0, 1, PPQ) + b"MTrk" + struct.pack(">I", len(track)) + track


# ---------------------------------------------------------------------------------------------------------------
# Harmony.


class Chord:
    def __init__(self, tonic: int, mode: str, degree: int, ext: str, bar: int, bars: int):
        scale = MODES[mode]
        semis = [scale[(degree + i) % 7] + 12 * ((degree + i) // 7) for i in STACKS[ext]]
        self.root_pc = (tonic + semis[0]) % 12
        self.ints = [s - semis[0] for s in semis]          # above the root: [0, 3, 7, 10], ...
        self.bar, self.bars = bar, bars
        self.degree, self.mode = degree, mode

    @property
    def pcs(self) -> list[int]:
        ints = self.ints if len(self.ints) < 5 else [i for j, i in enumerate(self.ints) if j != 2]   # ninths: no 5th
        return [(self.root_pc + i) % 12 for i in ints]

    def root(self, lo=33) -> int:
        return lo + (self.root_pc - lo) % 12

    def third(self) -> int:
        return self.ints[1]

    def fifth(self) -> int:
        return self.ints[2] if len(self.ints) > 2 and self.ints[2] in (6, 7, 8) else 7

    def seventh(self) -> int:
        return self.ints[3] if len(self.ints) > 3 and self.ints[3] in (9, 10, 11) else 12


def voicings(pcs: list[int], lo: int, hi: int) -> list[list[int]]:
    out = []
    for start in range(lo, hi + 1):
        if start % 12 not in pcs:
            continue
        i = pcs.index(start % 12)
        order = pcs[i:] + pcs[:i]
        notes = [start]
        for pc in order[1:]:
            n = notes[-1] + 1
            while n % 12 != pc:
                n += 1
            notes.append(n)
        if notes[-1] <= hi:
            out.append(notes)
    return out


def voice(pcs: list[int], prev: list[int] | None, lo: int, hi: int) -> list[int]:
    cands = voicings(pcs, lo, hi) or voicings(pcs, lo - 12, hi + 12)
    if not prev:
        mid = (lo + hi) / 2
        return min(cands, key=lambda v: abs(sum(v) / len(v) - mid))
    def dist(v):
        return sum(min(abs(n - p) for p in prev) for n in v) + sum(min(abs(n - p) for n in v) for p in prev)
    return min(cands, key=dist)


def numeral(c: Chord) -> str:
    r = ["I", "II", "III", "IV", "V", "VI", "VII"][c.degree % 7]
    if MODES[c.mode][c.degree % 7] < MODES["major"][c.degree % 7]:
        r = "b" + r   # below the major scale's: bVII, bVI, bIII
    if c.ints[1] == 3:
        r = r.lower()
    if c.fifth() == 6:
        r += "o"
    return r


# ---------------------------------------------------------------------------------------------------------------
# A pattern being written: the notes, the chords under it, and where a sixteenth falls once swung.


class Ctx:
    def __init__(self, genre: dict, index: int, rng: random.Random):
        mode, degrees, per = genre["progs"][index % len(genre["progs"])]
        self.tonic = PC[genre["keys"][index % len(genre["keys"])]]
        self.mode = mode
        self.tempo = genre["tempos"][index % len(genre["tempos"])]
        self.swing = genre["swing"]
        self.rng = rng
        self.chords = []
        bar = 0
        while bar < 4:   # at least four bars: a short progression is played again
            for d in degrees:
                self.chords.append(Chord(self.tonic, mode, d, genre["ext"], bar, per))
                bar += per
        self.bars = bar
        self.notes: list[tuple[float, float, int, int]] = []
        scale = MODES[mode]
        self.scale = scale
        self.key_name = f"{NAMES[self.tonic]} {mode}"
        self.prog_name = "-".join(numeral(c) for c in self.chords[: len(degrees)])

    def at(self, bar: int, step: float) -> float:
        """The beat a sixteenth of a bar falls on, swung."""
        kind, s = self.swing
        beat = bar * 4 + step / 4
        if step != int(step):
            return beat
        step = int(step)
        if kind == "16" and step % 2 == 1:
            beat = bar * 4 + (step - 1) / 4 + s * 0.5
        elif kind == "8" and step % 4 == 2:
            beat = bar * 4 + (step - 2) / 4 + s
        return beat

    def hit(self, bar, step, steps, key, vel, length=None):
        start = self.at(bar, step)
        end = self.at(bar, step + steps) if length is None else start + length
        vel += self.rng.randint(-4, 4)
        self.notes.append((start, max(0.05, end - start - 0.02), key, vel))

    def bars_of(self):
        """(bar, chord, next chord, whether the chord's last bar, the bar's index in the chord)."""
        for i, c in enumerate(self.chords):
            nxt = self.chords[(i + 1) % len(self.chords)]
            for b in range(c.bars):
                yield c.bar + b, c, nxt, b == c.bars - 1, b


# ---------------------------------------------------------------------------------------------------------------
# Drums.


def drum_pattern(ctx: Ctx, grid: dict[str, str], fill: bool, busy: bool):
    grid = dict(grid)
    if busy:
        s = list(grid.get("S", "." * 16))
        for i in (7, 9, 15):
            if s[i] == ".":
                s[i] = "g"
        grid["S"] = "".join(s)
        if "H" in grid:
            h, o = list(grid["H"]), list(grid.get("O", "." * 16))
            h[14], o[14] = ".", "x"
            grid["H"], grid["O"] = "".join(h), "".join(o)
    for bar in range(4):
        g = dict(grid)
        if fill and bar == 3:
            for line in ("H", "O", "R"):
                if line in g:
                    g[line] = g[line][:8] + "." * 8
            g["S"] = g.get("S", "." * 16)[:8] + "x.x.x.xX"
            g["T"] = g.get("T", "." * 16)[:8] + "...x.x.."
            g["K"] = g.get("K", "." * 16)[:8] + "x......."
        if fill and bar == 0:
            g["X"] = "x" + g.get("X", "." * 16)[1:]
        for line, steps in g.items():
            key = DRUM_NOTES[line]
            for step, ch in enumerate(steps):
                if ch == ".":
                    continue
                if line == "H" and g.get("O", ".")[step:step + 1] not in ("", "."):
                    continue   # an open hat there instead
                base = {"X": 118, "x": 96, "g": 44, "r": 84, "t": 84}[ch]
                if line in "HRO" and ch in "xX":
                    base += 10 if step % 4 == 0 else (0 if step % 2 == 0 else -14)
                if ch in "rt":   # a roll inside one sixteenth
                    n = 2 if ch == "r" else 3
                    for k in range(n):
                        ctx.hit(bar, step + k / n, 1 / n, key, base - 10 + k * 8, length=0.05)
                    continue
                ctx.hit(bar, step, 1, key, base, length=0.1 if line != "X" else 1.0)


# ---------------------------------------------------------------------------------------------------------------
# Bass.


def bass(ctx: Ctx, style: str):
    if style == "Sub drone":
        ctx.notes.append((0, ctx.bars * 4 - 0.05, 33 + (ctx.tonic - 33) % 12, 96))
        return
    for bar, c, nxt, last, k in ctx.bars_of():
        r, f, o, t = c.root(), c.root() + c.fifth(), c.root() + 12, c.root() + c.third()
        nr = nxt.root()
        if style == "Held":
            if k == 0:
                ctx.hit(bar, 0, 16 * c.bars, r, 100)
        elif style == "Root eighths":
            for s in range(0, 16, 2):
                ctx.hit(bar, s, 2, r, 104 if s % 4 == 0 else 86, length=0.42)
        elif style == "Root and fifth":
            for s, n in ((0, r), (4, f), (8, r), (12, f if not last else nr + (1 if nr < r else -1) + 0)):
                ctx.hit(bar, s, 4, n, 100 if s == 0 else 88, length=0.9)
        elif style == "Slow fifths":
            ctx.hit(bar, 0, 8, r, 96)
            ctx.hit(bar, 8, 8, f, 84)
        elif style == "Octaves":
            for s in range(0, 16, 2):
                ctx.hit(bar, s, 2, o if s % 4 else r, 84 if s % 4 else 106, length=0.4)
        elif style == "Syncopated":
            for (s, n, ln) in ((0, r, 3), (3, r, 3), (6, f, 2), (10, r, 2), (12, r, 1), (14, o, 2)):
                if last and s == 14:
                    n = nr - 1 if nr - 1 >= 28 else nr + 1   # leading into the next root
                ctx.hit(bar, s, ln, n, 108 if s == 0 else 90)
        elif style == "Gallop":
            for b in range(4):
                for s, ln in ((0, 2), (2, 1), (3, 1)):
                    ctx.hit(bar, b * 4 + s, ln, r, 104 if s == 0 else 82, length=ln * 0.22)
        elif style == "Walking":
            third = r + c.third() if k % 2 == 0 else o
            line = [r if k % 2 == 0 else o, third, f, None]
            target = nr if not (k < c.bars - 1) else r
            while target - line[2] > 6:
                target -= 12
            while line[2] - target > 6:
                target += 12
            line[3] = target + (1 if target < line[2] else -1)
            for i, n in enumerate(line):
                ctx.hit(bar, i * 4, 4, n, 100 if i == 0 else 88, length=0.95)
        elif style == "Offbeat":
            for s in (2, 6, 10, 14):
                ctx.hit(bar, s, 2, r, 104, length=0.35)
        elif style == "Rolling sixteenths":
            for s in range(16):
                if s % 4:
                    ctx.hit(bar, s, 1, o if s % 8 == 7 else r, 96 if s % 2 else 78, length=0.2)
        elif style == "Funk":
            sev = r + c.seventh()
            for s, n, ln, v in ((0, r, 2, 112), (3, o, 1, 98), (4, r, 1, 44), (6, r, 1, 90), (7, f, 1, 96),
                                (10, o, 1, 106), (12, r, 1, 80), (14, sev, 2, 92)):
                ctx.hit(bar, s, ln, n, v, length=ln * 0.2)
        elif style == "808":
            low = c.root(28)
            hits = ((0, low, 7), (7, low, 3), (10, low + 12 if k % 2 else low, 6))
            for s, n, ln in hits:
                ctx.hit(bar, s, ln, n, 110)
        elif style == "One drop":
            for s, n, ln in ((0, r, 5), (6, r, 2), (8, f, 2), (10, t, 2), (12, f, 3)):
                ctx.hit(bar, s, ln, n, 104 if s == 0 else 88)
        elif style == "Dotted":
            for s, n in ((0, r), (3, r), (6, o), (9, r), (12, f), (14, r)):
                ctx.hit(bar, s, 2, n, 104 if s == 0 else 86, length=0.55)
        elif style == "Reese":
            for s, n, ln in ((0, r, 7), (8, r, 3), (12, f, 2), (14, r, 2)):
                ctx.hit(bar, s, ln, n, 100)
        else:
            raise ValueError(style)


# ---------------------------------------------------------------------------------------------------------------
# Chords and pads: one set of rhythms, voiced in a different range.


def chordal(ctx: Ctx, style: str, lo: int, hi: int):
    prev = None
    if style == "Drone and motion":
        drone = 48 + (ctx.tonic - 48) % 12
        ctx.notes.append((0, ctx.bars * 4 - 0.05, drone, 70))
        ctx.notes.append((0, ctx.bars * 4 - 0.05, drone + 7, 60))
    for bar, c, nxt, last, k in ctx.bars_of():
        if k == 0:
            if style == "Open voicing":
                prev = voice(c.pcs, prev, 55, 79)
            elif style == "Drone and motion":
                prev = voice(c.pcs, prev, 62, 81)
            else:
                prev = voice(c.pcs, prev, lo, hi)
        v = prev
        span = 16 * c.bars
        def play(step, steps, vel, roll=0.0, length=None, order=None):
            ns = v if order is None else order
            for i, n in enumerate(ns):
                start = ctx.at(bar, step) + i * roll
                end = ctx.at(bar, step + steps) if length is None else ctx.at(bar, step) + length
                ctx.notes.append((start, max(0.05, end - start - 0.03), n, vel + ctx.rng.randint(-3, 3)))
        if style in ("Held", "Open voicing"):
            if k == 0:
                if style == "Open voicing":
                    ctx.hit(bar, 0, span, c.root(36), 74)
                play(0, span, 76)
        elif style == "Swelling":
            if k == 0:
                for i, n in enumerate(v):
                    start = ctx.at(bar, 0) + i * 0.35
                    ctx.notes.append((start, span / 4 - i * 0.35 - 0.05, n, 56 + i * 8))
        elif style == "Re-struck":
            for s in (0, 8):
                play(s, 8, 70 if s == 0 else 60)
        elif style == "Drone and motion":
            if k == 0:
                for n in v[-2:]:
                    ctx.notes.append((ctx.at(bar, 0), span / 4 - 0.05, n, 72))
        elif style == "Pulse eighths":
            for s in range(0, 16, 2):
                play(s, 2, 96 if s % 4 == 0 else 72, length=0.4)
        elif style == "Quarter notes":
            for s in (0, 4, 8, 12):
                play(s, 4, 88 if s == 0 else 76, length=0.85)
        elif style == "Offbeat stabs":
            for s in (2, 6, 10, 14):
                play(s, 2, 96 if s == 2 else 84, length=0.2)
        elif style == "Pushes":
            for s, ln, vel in ((0, 5, 96), (6, 2, 80), (10, 3, 90), (14, 2, 76)):
                play(s, ln, vel)
        elif style == "Skank":
            for s in (4, 12):
                play(s, 2, 92, length=0.25)
        elif style == "Double skank":
            for s in (4, 6, 12, 14):
                play(s, 2, 92 if s in (4, 12) else 70, length=0.2)
        elif style == "Charleston":
            play(0, 6, 88, length=0.9)
            play(6, 2, 80, length=0.4)
            if k % 2 == 1 or c.bars == 1 and bar % 2 == 1:
                play(12, 2, 72, length=0.4)
        elif style == "House stab":
            for s in (3, 6, 10, 14):
                play(s, 2, 100 if s == 3 else 86, length=0.28)
        elif style == "Strum":
            for s, down in ((0, True), (4, True), (6, False), (10, False), (12, True), (14, False)):
                order = v if down else list(reversed(v))
                play(s, 2 if s else 4, 94 if down else 70, roll=0.025, order=order, length=0.9 if s in (0, 4) else 0.45)
        elif style == "Rhodes comp":
            play(0, 10, 80, roll=0.015)
            play(10, 6, 70, roll=0.015)
        elif style == "Gate sixteenths":
            for s in range(16):
                if s % 4 != 3:
                    play(s, 1, 88 if s % 4 == 0 else 70, length=0.17)
        else:
            raise ValueError(style)


# ---------------------------------------------------------------------------------------------------------------
# Arpeggios.


def arp(ctx: Ctx, style: str):
    prev = None
    idx = 0
    for bar, c, nxt, last, k in ctx.bars_of():
        if k == 0:
            prev = voice(c.pcs, prev, 55, 74)
            idx = 0
        v = prev
        ext = v + [n + 12 for n in v]
        up = v + [v[0] + 12]
        rate, seq, gate = 1, up, None
        if style == "Up 16ths":
            pass
        elif style == "Up eighths":
            rate = 2
        elif style == "Down":
            seq = list(reversed(up))
        elif style == "Up and down":
            seq = up + list(reversed(up))[1:-1]
        elif style == "Broken":
            seq = [ext[i] for i in (0, 2, 1, 3, 2, 4, 3, 5) if i < len(ext)]
        elif style == "Octave pluck":
            r = v[0]
            seq = [r, r + 12, r + c.fifth(), r + 12]
        elif style == "Pinging":
            gate = "x.xx.x.xx.x.x.xx"
        elif style == "Wide":
            seq, rate = ext, 2
        elif style == "Random":
            seq = None
        elif style == "Triplets":
            seq = up + list(reversed(up))[1:-1]
            for i in range(12):
                n = seq[idx % len(seq)]
                idx += 1
                ctx.notes.append((bar * 4 + i / 3, 0.28, n, (98 if i % 3 == 0 else 74) + ctx.rng.randint(-4, 4)))
            continue
        else:
            raise ValueError(style)
        for s in range(0, 16, rate):
            if gate and gate[s] == ".":
                continue
            if seq is None:
                if ctx.rng.random() < 0.2:
                    continue
                n = ctx.rng.choice(ext)
            else:
                n = seq[idx % len(seq)]
                idx += 1
            ln = rate * 0.25 * (1.6 if style == "Wide" else 0.8)
            ctx.hit(bar, s, rate, n, 100 if s % 4 == 0 else 76, length=ln)


# ---------------------------------------------------------------------------------------------------------------
# Leads: a two-bar rhythm said again, its pitches following the chords, ending on the key's root.

RHYTHMS = {
    "Hook": [(0, 2), (2, 2), (4, 4), (10, 2), (12, 4), (16, 2), (18, 2), (20, 2), (22, 6)],
    "Long tones": [(0, 12), (12, 4), (16, 14)],
    "Call and answer": [(0, 2), (2, 2), (4, 2), (6, 6), (20, 2), (22, 2), (24, 8)],
    "Riff": [(0, 1), (1, 1), (2, 2), (4, 1), (6, 2), (8, 1), (9, 1), (10, 2), (12, 4),
             (16, 1), (17, 1), (18, 2), (20, 1), (22, 2), (24, 2), (26, 2), (28, 4)],
    "Runs": [(i, 1) for i in range(8)] + [(8, 6), (16, 2), (18, 2)] + [(20 + i, 1) for i in range(4)] + [(24, 8)],
    "Sparse": [(0, 6), (8, 2), (10, 6), (24, 8)],
    "Syncopated": [(0, 3), (3, 3), (6, 2), (10, 3), (13, 3), (16, 4), (22, 2), (24, 6)],
}


def lead(ctx: Ctx, style: str, pentatonic: bool):
    minor = 3 in ctx.scale
    steps = ([0, 3, 5, 7, 10] if minor else [0, 2, 4, 7, 9]) if pentatonic else ctx.scale
    pitches = sorted(ctx.tonic + s + 12 * o for o in range(3, 8) for s in steps)
    pitches = [p for p in pitches if 60 <= p <= 86]
    contour = [ctx.rng.choice((-2, -1, -1, 1, 1, 2)) for _ in RHYTHMS[style]]
    chord_at = {}
    for bar, c, *_ in ctx.bars_of():
        chord_at[bar] = c
    prev = min(pitches, key=lambda p: abs(p - 70))
    phrases = ctx.bars // 2
    for ph in range(phrases):
        notes = RHYTHMS[style]
        for j, (s, ln) in enumerate(notes):
            bar = ph * 2 + s // 16
            step = s % 16
            c = chord_at[bar]
            final = ph == phrases - 1 and j == len(notes) - 1
            if final:
                n = min((p for p in pitches if p % 12 == ctx.tonic), key=lambda p: abs(p - prev))
            elif step % 8 == 0:
                tones = [p for p in range(58, 88) if p % 12 in c.pcs]
                tones.sort(key=lambda p: abs(p - prev))
                n = tones[0] if (j + ph) % 3 else tones[min(1, len(tones) - 1)]
            else:
                i = min(range(len(pitches)), key=lambda i: abs(pitches[i] - prev))
                d = contour[j] if ph % 2 == 0 else -contour[j]
                i = max(0, min(len(pitches) - 1, i + d))
                n = pitches[i]
            if n > 84:
                n -= 12
            if n < 60:
                n += 12
            prev = n
            vel = 104 if step % 4 == 0 else 88
            ctx.hit(bar, step, ln, n, vel, length=ln * 0.25 * 0.9)


# ---------------------------------------------------------------------------------------------------------------


def make(genre_name: str, instrument: str, index: int) -> tuple[str, float, int, list]:
    g = GENRES[genre_name]
    rng = random.Random(f"{genre_name}/{instrument}/{index}")
    ctx = Ctx(g, index, rng)
    if instrument == "Drums":
        base = index % 3
        name, grid = g["drums"][base]
        fill, busy = index == 3, index == 4
        if fill:
            name += " with fill"
        if busy:
            name += ", busier"
        drum_pattern(ctx, grid, fill, busy)
        return name, ctx.tempo, 10, ctx.notes
    style = g[{"Bass": "bass", "Chords": "chords", "Arps": "arps", "Leads": "leads"}[instrument]][index] \
        if instrument != "Pads" else PADS[index]
    if instrument == "Bass":
        bass(ctx, style)
    elif instrument == "Chords":
        chordal(ctx, style, 52, 74)
    elif instrument == "Pads":
        chordal(ctx, style, 50, 76)
    elif instrument == "Arps":
        arp(ctx, style)
    elif instrument == "Leads":
        lead(ctx, style, g.get("pentatonic", False))
    return f"{style} in {ctx.key_name}, {ctx.prog_name}", ctx.tempo, 1, ctx.notes


INSTRUMENTS = ["Drums", "Bass", "Chords", "Arps", "Leads", "Pads"]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--out", type=Path, default=Path.home() / "Music" / "juce-hotload" / "MIDI")
    ap.add_argument("--force", action="store_true", help="rewrite files that are there already")
    a = ap.parse_args()
    wrote = kept = 0
    for inst in INSTRUMENTS:
        for genre in GENRES:
            folder = a.out / inst / genre
            folder.mkdir(parents=True, exist_ok=True)
            names = set()
            for i in range(5):
                name, tempo, channel, notes = make(genre, inst, i)
                base, n = name, 2
                while name in names:
                    name, n = f"{base} {n}", n + 1
                names.add(name)
                path = folder / f"{name}.mid"
                if path.exists() and not a.force:
                    kept += 1
                    continue
                path.write_bytes(midi_bytes(name, tempo, channel, notes))
                wrote += 1
    print(f"Wrote {wrote} files in {a.out}" + (f"; kept {kept} that were there already" if kept else "") + ".")
    return 0


if __name__ == "__main__":
    sys.exit(main())
