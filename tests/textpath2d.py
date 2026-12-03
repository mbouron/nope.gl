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

from pathlib import Path

import pynopegl as ngl
from pynopegl_utils.tests.cmp_render import test_render

W, H = 256, 256
TILE = 128

_FONT_DIR = Path(__file__).resolve().parent / "assets" / "fonts"
_LATIN = (_FONT_DIR / "Quicksand-Medium.ttf").as_posix()
_ARABIC = (_FONT_DIR / "Cairo-SemiBold.ttf").as_posix()
_JAPANESE = (_FONT_DIR / "TsukimiRounded-Regular.ttf").as_posix()
_EMOJI = (_FONT_DIR / "NotoColorEmoji-Subset.ttf").as_posix()

_RED = (0.85, 0.2, 0.2, 1.0)
_GREEN = (0.2, 0.7, 0.3, 1.0)
_BLUE = (0.15, 0.3, 0.85, 1.0)
_WHITE = (1.0, 1.0, 1.0, 1.0)
_BLACK = (0.0, 0.0, 0.0, 1.0)
_PANGRAM = "The quick brown fox jumps over the lazy dog"


def _color(color):
    return ngl.ColorPaint(color=color)


def _fonts(*paths):
    return [ngl.FontFace(path) for path in paths]


def _canvas(cfg: ngl.SceneCfg, *children, duration: float = 1.0):
    cfg.duration = duration
    bg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=_color((0.1, 0.1, 0.15, 1.0)))
    return ngl.Canvas2D(width=W, height=H, children=[bg, *children])


def _tile_box(index: int, margin: float = 6):
    """Box of the tile index of a 2x2 grid"""
    x, y = (index % 2) * TILE, (index // 2) * TILE
    return (x + margin, y + margin, TILE - 2 * margin, TILE - 2 * margin)


def _stroke(color=_BLUE, width=2.0, **kwargs):
    return ngl.Stroke2D(paint=_color(color), width=width, **kwargs)


def _anim_f(*keyframes):
    return ngl.AnimatedFloat([ngl.AnimKeyFrameFloat(t, v) for t, v in keyframes])


@test_render(tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def textpath2d_stroke(cfg: ngl.SceneCfg):
    """Strokes of the text outlines: centered with round joins, outside a fill, over a gradient, and a line
    whose bitmap emoji adds no outline"""
    gradient = ngl.LinearGradientPaint(
        start=(0, 0),
        end=(1, 1),
        stops=[ngl.ColorStop(position=0, color=_RED[:3]), ngl.ColorStop(position=1, color=_BLUE[:3])],
    )
    texts = [
        (dict(text="Ag", font_faces=_fonts(_LATIN), font_size=80), dict(stroke=_stroke(width=2, join="round"))),
        (
            dict(text="Ok", font_faces=_fonts(_LATIN), font_size=72),
            dict(fill=_color(_RED), stroke=_stroke(_WHITE, width=3, alignment="outside", join="miter")),
        ),
        (
            dict(text="こんにちは", font_faces=_fonts(_JAPANESE), font_size=22),
            dict(stroke=ngl.Stroke2D(paint=gradient, width=1.5)),
        ),
        (
            dict(text="Hi \U0001f44d!", font_faces=_fonts(_LATIN, _EMOJI), font_size=36),
            dict(stroke=_stroke(_WHITE, width=1.5)),
        ),
    ]
    draws = [
        ngl.DrawPath2D(
            path=ngl.TextPath2D(box=_tile_box(i), halign="center", valign="center", **text_kwargs), **draw_kwargs
        )
        for i, (text_kwargs, draw_kwargs) in enumerate(texts)
    ]
    return _canvas(cfg, *draws)


@test_render(keyframes=(0.2, 0.45, 0.7, 1.0), tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def textpath2d_trim(cfg: ngl.SceneCfg):
    """Text written stroke by stroke: the letters in the order of the text, right to left in Arabic, each
    contour at once, and the logical order of a bidirectional line"""
    write = _anim_f((0, 0), (1, 1))
    texts = [
        (dict(text="write", font_faces=_fonts(_LATIN), font_size=44), "path"),
        (dict(text="مرحبا", font_faces=_fonts(_ARABIC), font_size=44), "path"),
        (dict(text="write", font_faces=_fonts(_LATIN), font_size=44), "contour"),
        (dict(text="abc مرحبا 123", font_faces=_fonts(_LATIN, _ARABIC), font_size=20), "path"),
    ]
    draws = [
        ngl.DrawPath2D(
            path=ngl.TrimPath2D(
                path=ngl.TextPath2D(box=_tile_box(i), halign="center", valign="center", **text_kwargs),
                end=write,
                mode=mode,
            ),
            stroke=_stroke(_WHITE, width=2.5, cap="round", join="round"),
        )
        for i, (text_kwargs, mode) in enumerate(texts)
    ]
    return _canvas(cfg, *draws)


@test_render(keyframes=(0.0, 0.5), tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def textpath2d_dash(cfg: ngl.SceneCfg):
    """Dashed letter outlines: marching dashes, dots of no length with round caps, a dashed outline over its
    fill, and dashes along two lines"""
    flow = _anim_f((0, 0), (1, 12))
    texts = [
        (dict(text="dash", font_size=52), dict(intervals=(6, 3), offset=flow), dict(cap="butt")),
        (dict(text="dots", font_size=52), dict(intervals=(0, 5)), dict(cap="round", width=2.5)),
        (dict(text="Fill", font_size=56), dict(intervals=(8, 4)), dict(cap="square")),
        (dict(text="one\ntwo", font_size=40), dict(intervals=(10, 3, 2, 3), offset=flow), dict(cap="butt")),
    ]
    draws = []
    for i, (text_kwargs, dash_kwargs, stroke_kwargs) in enumerate(texts):
        text = ngl.TextPath2D(
            box=_tile_box(i), font_faces=_fonts(_LATIN), halign="center", valign="center", **text_kwargs
        )
        fill = _color(_RED) if i == 2 else None
        draws.append(
            ngl.DrawPath2D(
                path=ngl.DashPath2D(path=text, **dash_kwargs),
                stroke=_stroke(_WHITE, **{"width": 1.5, **stroke_kwargs}),
            )
        )
        if fill:
            draws.insert(len(draws) - 1, ngl.DrawPath2D(path=text, fill=fill))
    return _canvas(cfg, *draws)


@test_render(keyframes=(0.0, 0.25, 0.75, 1.0), tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def textpath2d_morph(cfg: ngl.SceneCfg):
    """Morphed text paths: a word into the same word laid out larger elsewhere interpolates, two different words
    do not and switch at the middle"""
    ratio = _anim_f((0, 0), (1, 1))
    small = ngl.TextPath2D(text="morph", font_faces=_fonts(_LATIN), font_size=26, box=(8, 8, 240, 112))
    large = ngl.TextPath2D(
        text="morph", font_faces=_fonts(_LATIN), font_size=64, box=(8, 8, 240, 112), halign="right", valign="bottom"
    )
    one = ngl.TextPath2D(
        text="one", font_faces=_fonts(_LATIN), font_size=56, box=(8, 136, 240, 112), halign="center", valign="center"
    )
    two = ngl.TextPath2D(
        text="two", font_faces=_fonts(_LATIN), font_size=56, box=(8, 136, 240, 112), halign="center", valign="center"
    )
    draws = [
        ngl.DrawPath2D(path=ngl.PathMorph2D(path0=small, path1=large, ratio=ratio), fill=_color(_RED)),
        ngl.DrawPath2D(path=ngl.PathMorph2D(path0=one, path1=two, ratio=ratio), fill=_color(_GREEN)),
    ]
    return _canvas(cfg, *draws)


@test_render(keyframes=(0.0, 0.5, 1.0), tolerance=1)
@ngl.scene(width=W, height=H)
def textpath2d_fill(cfg: ngl.SceneCfg):
    """A DrawPath2D fill of a TextPath2D overlays the Text2D of the same parameters pixel for pixel. The top
    tiles show the path fills; the bottom tiles hold the 8-bit differences of the Text2D and path coverages,
    red where the Text2D covers more, green where the path does: they must stay black. The glyphs do not
    overlap (a path fills their union, Text2D blends them) and the boxes start off the pixel grid."""

    def layouts():
        """Fresh nodes for each draw: draw nodes do not share their animations"""
        return [
            dict(
                text=_PANGRAM,
                font_faces=_fonts(_LATIN),
                font_size=_anim_f((0, 15), (1, 19)),
                letter_spacing=_anim_f((0, 0), (1, 1.5)),
                letter_spacing_mode="after",
                halign="justify",
                max_lines=4,
                ellipsis=True,
            ),
            dict(
                text="Hi こんにちは\nfallback 123",
                font_faces=_fonts(_LATIN, _JAPANESE),
                font_size=17,
                letter_spacing=1.5,
                word_spacing=_anim_f((0, 0), (1, 8)),
                line_height=1.3,
                halign="center",
                valign="center",
            ),
        ]

    def box(index):
        x, y, w, h = _tile_box(index)
        return (x + 0.31, y + 0.37, w, h)

    draws = [
        ngl.DrawPath2D(path=ngl.TextPath2D(box=box(i), **layout), fill=_color(_WHITE))
        for i, layout in enumerate(layouts())
    ]

    # Differences on a black background: the coverages of each node added in its channel, then the coverages
    # of the other one subtracted from it
    draws.append(ngl.DrawRect2D(rect=(0, TILE, W, TILE), fill=_color(_BLACK)))
    for i in range(2):
        diff_box = box(2 + i)
        red, green = _color((1, 0, 0, 1)), _color((0, 1, 0, 1))
        draws += [
            ngl.Text2D(box=diff_box, fill=red, blend_mode="add", **layouts()[i]),
            ngl.DrawPath2D(path=ngl.TextPath2D(box=diff_box, **layouts()[i]), fill=green, blend_mode="add"),
            ngl.DrawPath2D(path=ngl.TextPath2D(box=diff_box, **layouts()[i]), fill=red, blend_mode="subtract"),
            ngl.Text2D(box=diff_box, fill=green, blend_mode="subtract", **layouts()[i]),
        ]
    # The subtractions also lowered the alpha
    draws.append(ngl.DrawRect2D(rect=(0, TILE, W, TILE), fill=_color(_BLACK), blend_mode="add"))
    return _canvas(cfg, *draws)
