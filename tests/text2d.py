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
from pynopegl_utils.misc import load_media
from pynopegl_utils.tests.cmp_render import test_render

W, H = 256, 256
TILE = 128

_FONT_DIR = Path(__file__).resolve().parent / "assets" / "fonts"
_LATIN = (_FONT_DIR / "Quicksand-Medium.ttf").as_posix()
_ARABIC = (_FONT_DIR / "Cairo-SemiBold.ttf").as_posix()
_JAPANESE = (_FONT_DIR / "TsukimiRounded-Regular.ttf").as_posix()

_RED = (0.85, 0.2, 0.2, 1.0)
_BLUE = (0.15, 0.3, 0.85, 1.0)
_WHITE = (1.0, 1.0, 1.0, 1.0)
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


@test_render(tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_fill_stroke(cfg: ngl.SceneCfg):
    """Fill, stroke, and the stroke alignments"""
    texts = [
        dict(fill=_color(_WHITE)),
        dict(stroke=ngl.Stroke2D(paint=_color(_BLUE), width=3, join="round")),
        dict(fill=_color(_RED), stroke=ngl.Stroke2D(paint=_color(_WHITE), width=3, alignment="inside")),
        dict(fill=_color(_RED), stroke=ngl.Stroke2D(paint=_color(_WHITE), width=3, alignment="outside")),
    ]
    draws = [
        ngl.Text2D(
            text="Ag",
            font_faces=_fonts(_LATIN),
            font_size=80,
            box=_tile_box(i),
            halign="center",
            valign="center",
            **kwargs,
        )
        for i, kwargs in enumerate(texts)
    ]
    return _canvas(cfg, *draws)


@test_render(tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_layout(cfg: ngl.SceneCfg):
    """Wrapping in the box: centered, right aligned, justified, cut with an ellipsis"""
    layouts = [
        dict(halign="center", valign="center"),
        dict(halign="right", valign="bottom"),
        dict(halign="justify"),
        dict(max_lines=3, ellipsis=True),
    ]
    draws = [
        ngl.Text2D(text=_PANGRAM, font_faces=_fonts(_LATIN), font_size=17, box=_tile_box(i), fill=_color(_WHITE), **kwargs)
        for i, kwargs in enumerate(layouts)
    ]
    frames = [ngl.DrawRect2D(rect=_tile_box(i), fill=_color((0.2, 0.2, 0.3, 1.0))) for i in range(4)]
    return _canvas(cfg, *frames, *draws)


@test_render(tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_scripts(cfg: ngl.SceneCfg):
    """Right-to-left, bidirectional and font fallback"""
    texts = [
        dict(text="مرحبا بالعالم", font_faces=_fonts(_ARABIC)),
        dict(text="abc مرحبا 123 def", font_faces=_fonts(_LATIN, _ARABIC)),
        dict(text="Hi こんにちは", font_faces=_fonts(_LATIN, _JAPANESE)),
        dict(text="مرحبا", font_faces=_fonts(_ARABIC), direction="ltr", halign="start"),
    ]
    draws = [
        ngl.Text2D(font_size=24, box=_tile_box(i), valign="center", fill=_color(_WHITE), **kwargs)
        for i, kwargs in enumerate(texts)
    ]
    return _canvas(cfg, *draws)


@test_render(tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_spacing(cfg: ngl.SceneCfg):
    """Letter spacing, word spacing and line height"""
    texts = [
        dict(text="spaced", letter_spacing=6),
        dict(text="a b c", word_spacing=20),
        dict(text="one\ntwo\nthree", line_height=0.8),
        dict(text="one\ntwo\nthree", line_height=1.4),
    ]
    draws = [
        ngl.Text2D(font_faces=_fonts(_LATIN), font_size=22, box=_tile_box(i), fill=_color(_WHITE), **kwargs)
        for i, kwargs in enumerate(texts)
    ]
    return _canvas(cfg, *draws)


@test_render(tolerance=2, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_paints(cfg: ngl.SceneCfg):
    """Paints mapped onto the box: gradient, texture, gradient stroke"""
    gradient = dict(color0=(0.9, 0.8, 0.1), color1=(0.1, 0.5, 0.9), pos0=(0, 0), pos1=(1, 1))
    texture = ngl.Texture2D(data_src=ngl.Media(filename=load_media("city").filename))
    texts = [
        dict(fill=ngl.GradientPaint(**gradient)),
        dict(fill=ngl.TexturePaint(texture=texture, scaling="fill")),
        dict(stroke=ngl.Stroke2D(paint=ngl.GradientPaint(**gradient), width=4)),
        dict(fill=_color(_RED), paint_rect=(0, 0, 1, 1)),
    ]
    draws = [
        ngl.Text2D(
            text="Paint",
            font_faces=_fonts(_LATIN),
            font_size=44,
            box=_tile_box(i),
            halign="center",
            valign="center",
            **kwargs,
        )
        for i, kwargs in enumerate(texts)
    ]
    return _canvas(cfg, *draws)


@test_render(keyframes=4, tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_animated(cfg: ngl.SceneCfg):
    """Animated size, wrapping width, letter spacing and stroke width: the layout follows"""
    duration = 4.0

    def anim(values):
        times = [i * duration / (len(values) - 1) for i in range(len(values))]
        return ngl.AnimatedFloat([ngl.AnimKeyFrameFloat(t, v) for t, v in zip(times, values)])

    box = ngl.AnimatedVec4(
        [ngl.AnimKeyFrameVec4(0, (6, 134, 60, 116)), ngl.AnimKeyFrameVec4(duration, (6, 134, 244, 116))]
    )
    draws = [
        ngl.Text2D(text="Size", font_faces=_fonts(_LATIN), font_size=anim([12, 64]), box=_tile_box(0),
                   halign="center", valign="center", fill=_color(_WHITE)),
        ngl.Text2D(text="Spacing", font_faces=_fonts(_LATIN), font_size=20, letter_spacing=anim([0, 8]),
                   box=_tile_box(1), halign="center", valign="center", fill=_color(_WHITE)),
        ngl.Text2D(text=_PANGRAM, font_faces=_fonts(_LATIN), font_size=16, box=box, fill=_color(_WHITE)),
    ]
    stroke = ngl.Stroke2D(paint=_color(_BLUE), width=anim([0.5, 6]), join="round")
    draws.append(ngl.Text2D(text="W", font_faces=_fonts(_LATIN), font_size=72, box=(150, 140, 100, 100),
                            halign="center", valign="center", fill=_color(_RED), stroke=stroke))
    return _canvas(cfg, *draws, duration=duration)


@test_render(tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_transform_clip(cfg: ngl.SceneCfg):
    """Node transform around the anchor, rounded clip and opacity"""
    return _canvas(
        cfg,
        ngl.Text2D(text="Turn", font_faces=_fonts(_LATIN), font_size=56, box=(0, 0, 256, 128), halign="center",
                   valign="center", fill=_color(_WHITE), rotation=-15, scale=(1.2, 1.0), anchor=(128, 64)),
        ngl.Text2D(text="Clip", font_faces=_fonts(_LATIN), font_size=96, box=(0, 128, 256, 128), halign="center",
                   valign="center", fill=_color(_RED), clip_rect=(40, 150, 176, 70), clip_corner_radius=(20, 20),
                   opacity=0.7),
    )
