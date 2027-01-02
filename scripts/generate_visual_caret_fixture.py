#!/usr/bin/env python3
"""Generate an original minimal ligature/GDEF caret regression font.

Requires fontTools only when regenerating; the tiny committed test fixture
is not bundled in Raven. All glyph outlines are simple original rectangles.
"""
from pathlib import Path
import argparse

from fontTools.feaLib.builder import addOpenTypeFeaturesFromString
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.ttGlyphPen import TTGlyphPen


def rectangle(width):
    pen = TTGlyphPen(None)
    pen.moveTo((40, 0))
    for point in ((40, 700), (width-40, 700), (width-40, 0)):
        pen.lineTo(point)
    pen.closePath()
    return pen.glyph()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path,
                        default=Path(__file__).resolve().parent.parent / "tests/graphics/data/VisualCaretFixture.ttf")
    args = parser.parse_args()
    widths = {".notdef": 300, "f": 400, "i": 300, "fi": 700}
    fb = FontBuilder(1000, isTTF=True)
    fb.setupGlyphOrder(list(widths))
    fb.setupCharacterMap({ord("f"): "f", ord("i"): "i"})
    fb.setupGlyf({glyph: rectangle(width) for glyph,width in widths.items()})
    fb.setupHorizontalMetrics({glyph: (width, 40) for glyph,width in widths.items()})
    fb.setupHorizontalHeader(ascent=800, descent=-200)
    fb.setupNameTable({"familyName": "Raven Visual Caret Fixture", "styleName": "Regular",
                       "uniqueFontIdentifier": "RavenVisualCaretFixture-1",
                       "fullName": "Raven Visual Caret Fixture Regular",
                       "psName": "RavenVisualCaretFixture-Regular"})
    fb.setupOS2(sTypoAscender=800, sTypoDescender=-200, usWinAscent=800, usWinDescent=200)
    fb.setupPost()
    fb.setupMaxp()
    font=fb.font
    font.recalcTimestamp=False
    font["head"].created=font["head"].modified=2082844800
    addOpenTypeFeaturesFromString(font, """
        languagesystem DFLT dflt;
        languagesystem latn dflt;
        feature liga { sub f i by fi; } liga;
        table GDEF { LigatureCaretByPos fi 200; } GDEF;
    """)
    args.out.parent.mkdir(parents=True,exist_ok=True)
    font.save(args.out)
    print(f"Generated {args.out}")


if __name__=="__main__":
    main()
