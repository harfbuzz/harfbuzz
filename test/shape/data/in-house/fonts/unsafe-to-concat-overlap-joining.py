#!/usr/bin/env python3
"""Regenerate unsafe-to-concat-overlap-joining.ttf (requires fontTools)."""
from pathlib import Path
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.feaLib.builder import addOpenTypeFeaturesFromString

letters = {
    0x0020: "space",
    0x0627: "alef",
    0x0628: "beh",
    0x062F: "dal",
    0x0710: "alaph",
    0x0712: "beth",
    0x0715: "dalath",
    0x0718: "waw",
}
marks = {0x064E: "fatha", 0x0730: "pthaha"}
forms = ["beh.init", "beh.medi", "beh.fina", "alef.fina", "dal.fina",
         "alaph.fina", "alaph.fin2", "alaph.fin3", "alaph.med2",
         "beth.init", "beth.medi", "beth.fina", "dalath.fina", "waw.fina"]
glyphs = [".notdef"] + list(letters.values()) + list(marks.values()) + forms
fb = FontBuilder(1000, isTTF=True)
fb.setupGlyphOrder(glyphs)
fb.setupCharacterMap({**letters, **marks})
fb.setupGlyf({g: TTGlyphPen(None).glyph() for g in glyphs})
fb.setupHorizontalMetrics({g: (0 if g in marks.values() else 600, 0) for g in glyphs})
fb.setupHorizontalHeader(ascent=800, descent=-200)
fb.setupNameTable({"familyName": "Overlap joining test", "styleName": "Regular"})
fb.setupOS2()
fb.setupPost()
fb.setupMaxp()
fea = """
languagesystem DFLT dflt;
languagesystem arab dflt;
languagesystem syrc dflt;
table GDEF { GlyphClassDef , , [fatha pthaha], ; } GDEF;
feature init { sub beh by beh.init; sub beth by beth.init; } init;
feature medi { sub beh by beh.medi; sub beth by beth.medi; } medi;
feature fina {
  sub beh by beh.fina; sub alef by alef.fina; sub dal by dal.fina;
  sub beth by beth.fina; sub alaph by alaph.fina;
  sub dalath by dalath.fina; sub waw by waw.fina;
} fina;
feature fin2 { sub alaph by alaph.fin2; } fin2;
feature fin3 { sub alaph by alaph.fin3; } fin3;
feature med2 { sub alaph by alaph.med2; } med2;
feature curs {
  lookupflag RightToLeft IgnoreMarks;
  pos cursive beh <anchor 600 0> <anchor 0 100>;
  pos cursive alef <anchor 600 0> <anchor NULL>;
  pos cursive dal <anchor 600 0> <anchor 0 100>;
} curs;
"""
addOpenTypeFeaturesFromString(fb.font, fea)
fb.font.recalcTimestamp = False
fb.font['head'].created = fb.font['head'].modified = 3406620153
fb.save(Path(__file__).with_suffix('.ttf'))
