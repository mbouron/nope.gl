#
# Copyright 2026 Matthieu Bouron <matthieu.bouron@gmail.com>
#
# Licensed to the Apache Software Foundation (ASF) under one
# or more contributor license agreements.  See the NOTICE file
# distributed with this work for additional information
# regarding copyright ownership.  The ASF licenses this file
# to you under the Apache License, Version 2.0 (the
# "License"); you may not use this file except in compliance
# with the License.  You may obtain a copy of the License at
#
#   http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing,
# software distributed under the License is distributed on an
# "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
# KIND, either express or implied.  See the License for the
# specific language governing permissions and limitations
# under the License.
#

"""Generate the color fonts of the tests made for them: python make_test_fonts.py (requires fonttools and pillow)"""

import io
from pathlib import Path

from fontTools.fontBuilder import FontBuilder
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import newTable
from fontTools.ttLib.tables.sbixGlyph import Glyph as SbixGlyph
from fontTools.ttLib.tables.sbixStrike import Strike as SbixStrike
from PIL import Image, ImageDraw

_DIR = Path(__file__).resolve().parent
_UPEM = 1000


def _empty_glyph():
    return TTGlyphPen(None).glyph()


def _font_builder(name: str, glyph_order, cmap, advances, outlines):
    """The glyphs without outline are empty, their advance 1 em by default"""
    fb = FontBuilder(_UPEM, isTTF=True)
    fb.setupGlyphOrder(glyph_order)
    fb.setupCharacterMap(cmap)
    fb.setupGlyf({name: outlines.get(name) or _empty_glyph() for name in glyph_order})
    fb.setupHorizontalMetrics({name: (advances.get(name, _UPEM), 0) for name in glyph_order})
    fb.setupHorizontalHeader(ascent=800, descent=-200)
    fb.setupNameTable({"familyName": name, "styleName": "Regular"})
    fb.setupOS2(sTypoAscender=800, sTypoDescender=-200, usWinAscent=800, usWinDescent=200)
    fb.setupPost()
    return fb


def _save(fb: FontBuilder, filename: str):
    """Without the times of the head table, for the same file at each run"""
    fb.font.recalcTimestamp = False
    fb.font["head"].created = fb.font["head"].modified = 0
    fb.save(_DIR / filename)


def _png(image: Image.Image) -> bytes:
    data = io.BytesIO()
    image.save(data, format="PNG")
    return data.getvalue()


def _arrow(size: int, body, tip) -> Image.Image:
    """An arrow pointing right on a rounded square, a dot in its top left corner: its mirror image differs"""
    image = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)
    s = size / 64
    draw.rounded_rectangle((2 * s, 2 * s, 62 * s, 62 * s), radius=12 * s, fill=body)
    draw.polygon(
        [
            (14 * s, 24 * s),
            (36 * s, 24 * s),
            (36 * s, 12 * s),
            (54 * s, 32 * s),
            (36 * s, 52 * s),
            (36 * s, 40 * s),
            (14 * s, 40 * s),
        ],
        fill=tip,
    )
    draw.ellipse((6 * s, 6 * s, 14 * s, 14 * s), fill=(255, 220, 40, 255))
    return image


def _bar(size: int, color) -> Image.Image:
    """A wide bar, half transparent at its bottom: the image placed below the baseline"""
    s = size / 64
    image = Image.new("RGBA", (int(48 * s), int(32 * s)), color)
    ImageDraw.Draw(image).rectangle((0, 16 * s, 48 * s, 32 * s), fill=color[:3] + (128,))
    return image


def make_sbix():
    """
    sbix: U+E000 an image, U+E001 its mirror image ('flip'), U+E002 its duplicate ('dupe'), U+E003 an image offset
    right and below the baseline. The strike of 64 ppem is drawn, the one of 32 ppem is green to tell it apart.
    """
    glyph_order = [".notdef", "space", "arrow", "arrow.flip", "arrow.dupe", "bar"]
    cmap = {0x20: "space", 0xE000: "arrow", 0xE001: "arrow.flip", 0xE002: "arrow.dupe", 0xE003: "bar"}
    fb = _font_builder("SbixTest", glyph_order, cmap, {"space": 500}, {})

    sbix = newTable("sbix")
    sbix.version = 1
    sbix.flags = 1
    for ppem, body, tip, bar in (
        (32, (40, 160, 60, 255), (255, 255, 255, 255), (40, 160, 60, 255)),
        (64, (200, 50, 50, 255), (255, 255, 255, 255), (60, 110, 230, 255)),
    ):
        strike = SbixStrike(ppem=ppem, resolution=72)
        for name in glyph_order:
            strike.glyphs[name] = SbixGlyph(glyphName=name)
        arrow = _png(_arrow(ppem, body, tip))
        strike.glyphs["arrow"] = SbixGlyph(glyphName="arrow", graphicType="png ", imageData=arrow)
        strike.glyphs["arrow.flip"] = SbixGlyph(glyphName="arrow.flip", graphicType="flip", referenceGlyphName="arrow")
        strike.glyphs["arrow.dupe"] = SbixGlyph(glyphName="arrow.dupe", graphicType="dupe", referenceGlyphName="arrow")
        strike.glyphs["bar"] = SbixGlyph(
            glyphName="bar",
            graphicType="png ",
            originOffsetX=ppem // 8,
            originOffsetY=-ppem // 4,
            imageData=_png(_bar(ppem, bar)),
        )
        sbix.strikes[ppem] = strike
    fb.font["sbix"] = sbix
    _save(fb, "SbixTest.ttf")


if __name__ == "__main__":
    make_sbix()
