#!/usr/bin/env python3
"""Regenerate unsafe-to-concat-overlap.ttf (requires fontTools)."""
from pathlib import Path
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.feaLib.builder import addOpenTypeFeaturesFromString

chars = " abcdefghijklmnopqrstuvwxyzTo<>!-x"
chars = list(dict.fromkeys(chars))
names = {c: "space" if c == " " else "uni%04X" % ord(c) for c in chars}
glyphs = [".notdef"] + list(names.values()) + ["lig", "alt", "mark"]
fb = FontBuilder(1000, isTTF=True)
fb.setupGlyphOrder(glyphs)
cmap = {ord(c): g for c, g in names.items()}
cmap[0x301] = "mark"
fb.setupCharacterMap(cmap)
fb.setupGlyf({g: TTGlyphPen(None).glyph() for g in glyphs})
fb.setupHorizontalMetrics({g: (0 if g == "mark" else 600, 0) for g in glyphs})
fb.setupHorizontalHeader(ascent=800, descent=-200)
fb.setupNameTable({"familyName": "Overlap test", "styleName": "Regular"})
fb.setupOS2()
fb.setupPost()
fb.setupMaxp()
fea = """
languagesystem DFLT dflt;
languagesystem latn dflt;
table GDEF { GlyphClassDef , [lig], [mark], ; } GDEF;
feature kern {
  lookupflag IgnoreLigatures;
  pos uni0054 uni006F -100;
  pos uni0054 uni0078 0;
} kern;
feature liga {
  lookupflag IgnoreMarks;
  sub uni0061 uni0062 uni0063 by lig;
  sub uni003C uni0021 uni002D uni002D by lig;
  sub uni0066 uni0061 by lig;
  sub uni0066 uni0062 by lig;
  sub uni0066 uni0063 by lig;
  sub uni0066 uni0064 by lig;
  sub uni0066 uni0065 by lig;
} liga;
feature calt {
  sub uni0061 uni0062' uni0064 by alt;
  sub uni0065 uni0062' uni0064 by alt;
  sub uni0066 uni0062' uni0064 by alt;
  sub uni0067 uni0062' uni0064 by alt;
  sub uni0068 uni0062' uni0064 by alt;
} calt;
feature rlig { rsub uni0061 uni0062' uni0065 by alt; } rlig;
feature dist { pos [uni0054 uni0061] [uni006F uni0062] -50; } dist;
"""
addOpenTypeFeaturesFromString(fb.font, fea)
fb.font.recalcTimestamp = False
fb.font['head'].created = fb.font['head'].modified = 3406620153
fb.save(Path(__file__).with_suffix('.ttf'))
