#!/usr/local/bin/python3
"""The signs on the knobs: real Egyptian hieroglyphs, each one a word that hints at what its knob does.
The outlines come from Noto Sans Egyptian Hieroglyphs (free font, OFL licence), fitted on a 24 x 24 grid.
Writes Shared/QueSigns.h for the plugins, and a script for the website when given a path:  signs.py [web/signs.js]
Each line: key: (sign number in Gardiner's list, Egyptian word, what it means, what the knob does)"""
import json, pathlib, re, sys, unicodedata
from fontTools.ttLib import TTFont
from fontTools.pens.svgPathPen import SVGPathPen
from fontTools.pens.transformPen import TransformPen
from fontTools.pens.boundsPen import BoundsPen
FONT = "/System/Library/Fonts/Supplemental/NotoSansEgyptianHieroglyphs-Regular.ttf"
SIGNS = {
 # QueMorph
 "become": ("L1", "kheper", "to become", "morph"),
 "face": ("D2", "her", "face", "whose formants you hear"),
 "pulse": ("F34", "ib", "heart", "whose dynamics you hear"),
 "blur": ("N4", "iadet", "dew, mist", "cutoff: how much detail is left"),
 "bone": ("T19", "qes", "bone", "level of the harmonics"),
 "dust": ("N33A", "shay", "grains of sand", "level of the noise"),
 "belief": ("N35A", "mu", "water", "wet"),
 "shout": ("A26", "ash", "to call out", "volume"),
 "wake": ("N28", "khai", "to rise, appear", "attack"),
 "letgo": ("V12", "sefekh", "to loosen, release", "release"),
 "before": ("N25", "khaset", "desert", "dry"),
 "knock": ("N28", "khai", "to rise, appear", "attack"),
 "linger": ("V12", "sefekh", "to loosen, release", "release"),
 "door": ("O32", "seba", "gateway", "gate"),
 "witness": ("N25", "khaset", "desert", "dry"),
 # QueCepstral
 "throat": ("F10", "khekh", "throat", "formant shift"),
 "shadow": ("Aa16", "ges", "side", "formant shift of the sides"),
 "ring": ("Y8", "sesheshet", "sistrum, the temple rattle", "resonance"),
 "forget": ("O32", "seba", "gateway", "gate"),
 "possess": ("L1", "kheper", "to become", "morph"),
 # QueFractal
 "again": ("F25", "wehem", "to repeat", "recursions"),
 "elbows": ("F40", "au", "to be wide, extend", "spread"),
 "hunger": ("G36", "wer", "great, how much", "amount"),
 "mother": ("F44", "iwa", "to inherit", "how much of the shape the copies keep"),
 "trunk": ("A36", "atekh", "to press through a sieve", "filter"),
 # Fractal Grain
 "seed": ("M33", "it", "barley, grain", "first number of the fractal"),
 "thorn": ("T22", "sen", "one of two", "second number of the fractal"),
 "fall": ("G35", "aq", "to enter", "zoom"),
 "drift": ("N31", "wat", "road", "left and right"),
 "sink": ("O41", "qay", "stairway, high place", "up and down"),
 "deeper": ("F25", "wehem", "to repeat", "iterations"),
 "walkers": ("D1", "tep", "head", "number of playheads"),
 "where": ("Q1", "set", "seat, place", "position"),
 "patience": ("M6", "ter", "time", "step time"),
 "bite": ("D42", "meh", "cubit, a length", "grain size"),
 "teeth": ("A53", "tut", "form, likeness", "grain shape"),
 "crowd": ("I1", "asha", "to be many", "density"),
 "gravity": ("A28", "qai", "to be high", "transpose"),
 "mood": ("E21", "Set", "storm, turmoil", "random volume"),
 "ears": ("F40", "au", "to be wide, extend", "stereo spread"),
 "floor": ("N16", "ta", "earth", "lowest note"),
 "ceiling": ("N1", "pet", "sky", "highest note"),
 "home": ("O1", "per", "house", "home note of the scale"),
 "thread": ("G37", "henes", "narrow", "width of the bands"),
 "glow": ("N35A", "mu", "water", "wet"),
 "fever": ("Q7", "seref", "heat, fever", "gain of the bands"),
 "wilt": ("A7", "wered", "tired, weak", "decay"),
 "hover": ("Y5", "men", "to stay, endure", "sustain"),
 "hands": ("P8", "kheru", "voice", "voices"),
}
font = TTFont(FONT); glyphs, cmap = font.getGlyphSet(), font.getBestCmap()
def char(code):
    m = re.fullmatch(r"([A-Za-z]+)(\d+)([A-Z]?)", code)
    return unicodedata.lookup(f"EGYPTIAN HIEROGLYPH {m[1].upper()}{int(m[2]):03d}{m[3]}")
def path(code):
    g = glyphs[cmap[ord(char(code))]]; b = BoundsPen(glyphs); g.draw(b); x0, y0, x1, y1 = b.bounds
    k = 24 / max(x1 - x0, y1 - y0); pen = SVGPathPen(glyphs, ntos=lambda v: f"{v:.2f}".rstrip("0").rstrip("."))
    g.draw(TransformPen(pen, (k, 0, 0, -k, 12 - k * (x0 + x1) / 2, 12 + k * (y0 + y1) / 2))); return pen.getCommands()
if __name__ == "__main__":
    here = pathlib.Path(__file__).resolve().parent.parent; paths = {c: path(c) for c in sorted({v[0] for v in SIGNS.values()})}
    rows = "\n".join(f'    if (is("{k}")) return "{paths[v[0]]}"; // {v[0]}' for k, v in SIGNS.items())
    (here/"Shared/QueSigns.h").write_text('// Made by Signs/signs.py. Change them there.\n#pragma once\n#include <cstring>\nnamespace que {\n// Filled outlines of hieroglyphs (Noto Sans Egyptian Hieroglyphs, OFL).\ninline const char* sign(const char* name) {\n    auto is = [name] (const char* n) { return std::strcmp(name, n) == 0; };\n' + rows + '\n    return "";\n}\n}\n')
    if len(sys.argv) > 1:
        pathlib.Path(sys.argv[1]).write_text("/* The hieroglyphs on the knobs, the same ones as in the plugins. Made by Que_Series/Signs/signs.py. */\nwindow.LWSigns = " + json.dumps({k: paths[v[0]] for k, v in SIGNS.items()}, separators=(",", ":")) + ";\n")
    print(len(SIGNS), "knobs,", len(paths), "signs")
