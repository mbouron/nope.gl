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

import math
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
_EMOJI = (_FONT_DIR / "NotoColorEmoji-Subset.ttf").as_posix()
_EMOJI_COLR = (_FONT_DIR / "NotoColorEmojiCOLRv1-Subset.ttf").as_posix()
_SBIX = (_FONT_DIR / "SbixTest.ttf").as_posix()
_COLR_FOREGROUND = (_FONT_DIR / "ColrForegroundTest.ttf").as_posix()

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
def text2d_supersample(cfg: ngl.SceneCfg):
    """Small text without (left) and with (right) supersampling"""
    texts = [
        dict(text=" ".join([_PANGRAM] * 3), font_faces=_fonts(_LATIN), font_size=9),
        dict(text="こんにちは、ありがとう。" * 6, font_faces=_fonts(_JAPANESE), font_size=10),
    ]
    draws = [
        ngl.Text2D(box=_tile_box(2 * row + col), fill=_color(_WHITE), supersample=supersample, **kwargs)
        for row, kwargs in enumerate(texts)
        for col, supersample in enumerate((False, True))
    ]
    return _canvas(cfg, *draws)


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


def _emoji_canvas(cfg: ngl.SceneCfg, emoji: str):
    """Color emoji: smaller than their images, among text whose paints and stroke they ignore, sequences (skin
    tone, flag, variation selector, ZWJ, keycap), larger and turned with an opacity"""
    stroke = ngl.Stroke2D(paint=_color(_BLUE), width=1)
    texts = [
        dict(text="\U0001F600\U0001F389\U0001F680", font_faces=_fonts(emoji), font_size=28),
        dict(text="Hi \U0001F44D\U0001F3FD 123", font_faces=_fonts(_LATIN, emoji), font_size=26, fill=_color(_RED),
             stroke=stroke),
        dict(text="\U0001F1EB\U0001F1F7\u2764\uFE0F\n\U0001F468\u200D\U0001F469\u200D\U0001F467 1\uFE0F\u20E3",
             font_faces=_fonts(_LATIN, emoji), font_size=30),
        dict(text="\U0001F389", font_faces=_fonts(emoji), font_size=96, rotation=20, anchor=(192, 192), opacity=0.6),
    ]
    draws = [
        ngl.Text2D(box=_tile_box(i), halign="center", valign="center", **{"fill": _color(_WHITE), **kwargs})
        for i, kwargs in enumerate(texts)
    ]
    return _canvas(cfg, *draws)


@test_render(tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_emoji(cfg: ngl.SceneCfg):
    """Color emoji of a bitmap font (CBDT)"""
    return _emoji_canvas(cfg, _EMOJI)


@test_render(tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_emoji_colr(cfg: ngl.SceneCfg):
    """Color emoji of a font of layers (COLRv1)"""
    return _emoji_canvas(cfg, _EMOJI_COLR)


@test_render(tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_emoji_sbix(cfg: ngl.SceneCfg):
    """Color glyphs of an sbix font: an image, its mirror image ('flip') and its duplicate ('dupe') at the size of their
    strike, an image right of its origin and below the baseline, then all of them smaller"""
    stroke = ngl.Stroke2D(paint=_color(_BLUE), width=1)
    texts = [
        dict(text="\uE000\uE001\uE002", font_size=64, box=(0, 8, W, 72)),
        dict(text="x\uE003x", font_size=64, box=(0, 88, W, 80), stroke=stroke),
        dict(text="\uE000\uE001\uE002 x\uE003x", font_size=24, box=(0, 184, W, 64)),
    ]
    draws = [
        ngl.Text2D(font_faces=_fonts(_LATIN, _SBIX), halign="center", valign="center", fill=_color(_WHITE), **kwargs)
        for kwargs in texts
    ]
    return _canvas(cfg, *draws)


@test_render(tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_emoji_colr_foreground(cfg: ngl.SceneCfg):
    """Glyphs of layers (COLRv0, then COLRv1) painted with the foreground color, the fill paint next to a letter:
    opaque, with an opacity, a gradient, and without fill"""
    gradient = ngl.LinearGradientPaint(
        start=(0, 0),
        end=(1, 0),
        stops=[ngl.ColorStop(position=0.0, color=_WHITE[:3]), ngl.ColorStop(position=1.0, color=_RED[:3])],
    )
    texts = [
        dict(fill=_color(_RED)),
        dict(fill=ngl.ColorPaint(color=_BLUE, opacity=0.5)),
        dict(fill=gradient),
        dict(stroke=ngl.Stroke2D(paint=_color(_WHITE), width=1)),
    ]
    draws = [
        ngl.Text2D(
            text="A\uE100\uE101",
            font_faces=_fonts(_LATIN, _COLR_FOREGROUND),
            font_size=36,
            box=_tile_box(i),
            halign="center",
            valign="center",
            **kwargs,
        )
        for i, kwargs in enumerate(texts)
    ]
    return _canvas(cfg, *draws)


def _anim_f(*keyframes):
    return ngl.AnimatedFloat([ngl.AnimKeyFrameFloat(t, v, easing) for t, v, easing in keyframes])


def _anim_v2(*keyframes):
    return ngl.AnimatedVec2([ngl.AnimKeyFrameVec2(t, v, easing) for t, v, easing in keyframes])


def _anim_v4(*keyframes):
    return ngl.AnimatedVec4([ngl.AnimKeyFrameVec4(t, v, easing) for t, v, easing in keyframes])


@test_render(keyframes=(0.1, 0.4, 0.8, 1.6), tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_effect_targets(cfg: ngl.SceneCfg):
    """Characters rising, words scaling up, lines revealed through their clip window, the text turning"""
    rise = ngl.Text2DEffect(
        target="char",
        char_delay=0.1,
        opacity=_anim_f((0, 0, "linear"), (0.3, 1, "linear")),
        translate=_anim_v2((0, (0, 1), "linear"), (0.4, (0, 0), "back_out")),
        translate_unit="part",
    )
    grow = ngl.Text2DEffect(
        target="word",
        word_delay=0.4,
        scale=_anim_v2((0, (0, 0), "linear"), (0.5, (1, 1), "back_out")),
    )
    reveal = ngl.Text2DEffect(
        target="line",
        line_delay=0.3,
        clip=True,
        clip_rect=_anim_v4((0, (0, 0, 0, 1), "linear"), (0.6, (0, 0, 1, 1), "linear")),
    )
    turn = ngl.Text2DEffect(
        target="text",
        rotation=_anim_f((0, -90, "linear"), (1.2, 0, "elastic_out")),
        opacity=_anim_f((0, 0, "linear"), (0.4, 1, "linear")),
    )
    texts = [
        dict(text="Rise", font_size=36, effects=[rise]),
        dict(text="two words", font_size=24, effects=[grow]),
        dict(text="one\ntwo\nthree", font_size=20, effects=[reveal]),
        dict(text="Turn", font_size=36, effects=[turn]),
    ]
    draws = [
        ngl.Text2D(font_faces=_fonts(_LATIN), box=_tile_box(i), halign="center", valign="center", fill=_color(_WHITE),
                   **kwargs)
        for i, kwargs in enumerate(texts)
    ]
    return _canvas(cfg, *draws, duration=2.0)


@test_render(keyframes=(0.2, 0.6, 1.0, 1.4), tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_effect_timing(cfg: ngl.SceneCfg):
    """Reversed stagger, per word delays, right-to-left order, stacked effects on a stroked text, effect end"""
    fade_in = lambda: _anim_f((0, 0, "linear"), (0.25, 1, "linear"))
    reversed_chars = ngl.Text2DEffect(target="char", start=0.5, char_delay=-0.1, opacity=fade_in())
    word_times = ngl.Text2DEffect(target="word", word_delays=[0.2, 0.7], word_delay=0.1, opacity=fade_in())
    arabic_chars = ngl.Text2DEffect(target="char", char_delay=0.15, opacity=fade_in())
    wobble = ngl.Text2DEffect(
        target="char",
        char_delay=0.1,
        rotation=_anim_f((0, -40, "linear"), (0.5, 0, "back_out")),
        scale=_anim_v2((0, (0.3, 0.3), "linear"), (0.5, (1, 1), "back_out")),
    )
    slide = ngl.Text2DEffect(
        target="line",
        translate=_anim_v2((0, (-1, 0), "linear"), (1, (0, 0), "back_out")),
        translate_unit="part",
        clip=True,
        clip_rect=(-0.05, -0.1, 1.1, 1.2),
    )
    dim = ngl.Text2DEffect(end=1.2, opacity=0.4)
    stroke = ngl.Stroke2D(paint=_color(_BLUE), width=2, join="round")
    draws = [
        ngl.Text2D(text="reversed", font_faces=_fonts(_LATIN), font_size=26, box=_tile_box(0), halign="center",
                   valign="center", fill=_color(_WHITE), effects=[reversed_chars]),
        ngl.Text2D(text="one two three four", font_faces=_fonts(_LATIN), font_size=20, box=_tile_box(1),
                   halign="center", valign="center", fill=_color(_WHITE), effects=[word_times]),
        ngl.Text2D(text="مرحبا بالعالم", font_faces=_fonts(_ARABIC), font_size=24, box=_tile_box(2),
                   halign="center", valign="center", fill=_color(_WHITE), effects=[arabic_chars]),
        ngl.Text2D(text="Stack", font_faces=_fonts(_LATIN), font_size=40, box=_tile_box(3), halign="center",
                   valign="center", fill=_color(_RED), stroke=stroke, effects=[wobble, slide, dim]),
    ]
    return _canvas(cfg, *draws, duration=2.0)


@test_render(keyframes=(0.25, 1.0), tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_line_ends(cfg: ngl.SceneCfg):
    """Centered lines ending with spaces counting in their width, lines ended by a line separator or the box
    hanging theirs, and the characters of a word line, spaces included, appearing one after the other"""
    def appear():
        return ngl.Text2DEffect(target="char", char_delay=0.05, opacity=_anim_f((0, 0, "linear"), (0.01, 1, "linear")))

    texts = [
        dict(text="one  \ntwo\nthree   "),
        dict(text="one  \u2028two\u2028three   "),
        dict(text="one two three four", box=_tile_box(2)[:2] + (60, _tile_box(2)[3])),
        dict(text="a b  c   d", effects=[appear()]),
    ]
    draws = [
        ngl.Text2D(font_faces=_fonts(_LATIN), font_size=20, halign="center", valign="center", fill=_color(_WHITE),
                   **{"box": _tile_box(i), **kwargs})
        for i, kwargs in enumerate(texts)
    ]
    return _canvas(cfg, *draws, duration=1.0)


@test_render(keyframes=(0.3, 0.6, 1.2), tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_effect_line_height(cfg: ngl.SceneCfg):
    """Lines rising into the box of their letters, spaced apart then overlapping"""
    def rise():
        return ngl.Text2DEffect(
            target="line",
            line_delay=0.2,
            translate=_anim_v2((0, (0, 1), "linear"), (0.6, (0, 0), "quadratic_out")),
            translate_unit="part",
            clip=True,
            clip_rect=(0, 0, 1, 1),
        )

    draws = [
        ngl.Text2D(text="one\ntwo\nthree", font_faces=_fonts(_LATIN), font_size=24, box=_tile_box(i),
                   halign="center", valign="center", line_height=line_height, fill=_color(_WHITE), effects=[rise()])
        for i, line_height in enumerate((1.6, 0.7))
    ]
    return _canvas(cfg, *draws, duration=1.5)


@test_render(keyframes=(0.2, 0.5, 1.0), tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_effect_padding(cfg: ngl.SceneCfg):
    """Words sliding in within clipping windows widened on their right, and turning around their padded center"""
    slide = ngl.Text2DEffect(
        target="word",
        word_delay=0.1,
        padding=(0, 0, 12, 0),
        translate=_anim_v2((0, (-1, 0), "linear"), (0.5, (0, 0), "quadratic_out")),
        translate_unit="part",
        clip=True,
    )
    turn = ngl.Text2DEffect(target="word", padding=(0, 4, 24, 4), rotation=_anim_f((0, 40, "linear"), (0.8, 0, "linear")))
    draws = [
        ngl.Text2D(text=text, font_faces=_fonts(_LATIN), font_size=22, box=_tile_box(i), halign="center",
                   valign="center", fill=_color(_WHITE), effects=[effect])
        for i, (text, effect) in enumerate((("sliding words", slide), ("turning words", turn)))
    ]
    return _canvas(cfg, *draws, duration=1.2)


@test_render(tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_shadow(cfg: ngl.SceneCfg):
    """Drop shadow and glow: blurred copies of the text under it, one offset, one stroked"""
    def text(box, **kwargs):
        return ngl.Text2D(text="shadow", font_faces=_fonts(_LATIN), font_size=48, box=box, halign="center",
                          valign="center", **kwargs)

    top, bottom = (8, 8, 240, 112), (8, 136, 240, 112)
    shadow = ngl.Effect2D(children=[text(top, fill=_color((0, 0, 0, 0.8)))], blur=3, translate=(4, 4))
    glow_paint = _color((1.0, 0.4, 0.8, 1.0))
    glow = ngl.Effect2D(children=[text(bottom, stroke=ngl.Stroke2D(paint=glow_paint, width=6))], blur=6)
    return _canvas(
        cfg,
        shadow,
        text(top, fill=_color(_WHITE)),
        glow,
        text(bottom, fill=_color(_WHITE)),
    )


@test_render(keyframes=(0.1, 0.4, 0.7, 1.2), tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_effect_gather(cfg: ngl.SceneCfg):
    """Letters leaving a point one after the other, growing around their center as they go; lines collapsing
    onto one row, their tops on the point"""
    leave = ngl.Text2DEffect(
        target="char",
        char_delay=0.05,
        gather=_anim_v2((0, (1, 1), "linear"), (0.5, (0, 0), "cubic_out")),
        gather_point=(40, 100),
        scale=_anim_v2((0, (0, 0), "linear"), (0.5, (1, 1), "cubic_out")),
        anchor=(0, -0.3),
    )
    collapse = ngl.Text2DEffect(
        target="line",
        gather=_anim_v2((0, (0, 0), "linear"), (1, (0, 1), "quadratic_in_out")),
        gather_point=(128, 200),
        anchor=(0, -0.8),
    )
    draws = [
        ngl.Text2D(text="from a point", font_faces=_fonts(_LATIN), font_size=26, box=(8, 8, 240, 112),
                   halign="center", valign="center", fill=_color(_WHITE), effects=[leave]),
        ngl.Text2D(text="three lines\nonto\none row", font_faces=_fonts(_LATIN), font_size=20, box=(8, 136, 240, 112),
                   halign="center", valign="center", fill=_color(_WHITE), effects=[collapse]),
    ]
    return _canvas(cfg, *draws, duration=1.5)


@test_render(keyframes=(0.2, 0.5, 0.8, 1.2), tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_effect_clip_feather(cfg: ngl.SceneCfg):
    """Soft wipes: lines revealed left to right one after the other behind a soft edge, a text revealed from
    its middle up and down"""
    sweep = _anim_v4((0, (0, 0, 0, 1), "linear"), (0.8, (0, 0, 1, 1), "linear"))
    wipe = ngl.Text2DEffect(target="line", line_delay=0.2, clip=True, clip_rect=sweep, clip_feather=(0, 0, 24, 0))
    open_up = _anim_v4((0, (0, 0.5, 1, 0), "linear"), (1, (0, 0, 1, 1), "quadratic_out"))
    middle = ngl.Text2DEffect(clip=True, clip_rect=open_up, clip_feather=(0, 10, 0, 10))
    draws = [
        ngl.Text2D(text="soft edges\nsweeping", font_faces=_fonts(_LATIN), font_size=28, box=(8, 8, 240, 112),
                   halign="center", valign="center", fill=_color(_WHITE), effects=[wipe]),
        ngl.Text2D(text="opening", font_faces=_fonts(_LATIN), font_size=40, box=(8, 136, 240, 112),
                   halign="center", valign="center", fill=_color(_WHITE), effects=[middle]),
    ]
    return _canvas(cfg, *draws, duration=1.5)


@test_render(keyframes=(0.2, 0.5, 0.8), tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_effect_shuffle(cfg: ngl.SceneCfg):
    """Start times shuffled: the characters within each word, the words across the text"""
    fade_in = lambda: _anim_f((0, 0, "linear"), (0.15, 1, "linear"))
    chars = ngl.Text2DEffect(target="char", char_delay=0.06, shuffle="word", shuffle_seed=42, opacity=fade_in())
    words = ngl.Text2DEffect(target="word", word_delay=0.15, shuffle="text", shuffle_seed=7, opacity=fade_in())
    draws = [
        ngl.Text2D(text="shuffled letters", font_faces=_fonts(_LATIN), font_size=26, box=(8, 8, 240, 112),
                   halign="center", valign="center", fill=_color(_WHITE), effects=[chars]),
        ngl.Text2D(text="one two three four five six", font_faces=_fonts(_LATIN), font_size=22,
                   box=(8, 136, 240, 112), halign="center", valign="center", fill=_color(_WHITE), effects=[words]),
    ]
    return _canvas(cfg, *draws, duration=1.0)


@test_render(keyframes=(0.1, 0.4, 0.9), tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_backgrounds(cfg: ngl.SceneCfg):
    """Background boxes of the lines, of the words and of the whole text, and line boxes revealed one after
    the other under their fading letters"""
    reveal = ngl.Text2DEffect(
        layer="background",
        target="line",
        line_delay=0.25,
        clip=True,
        clip_rect=_anim_v4((0, (0, 0, 0, 1), "linear"), (0.3, (0, 0, 1, 1), "linear")),
    )
    fade = ngl.Text2DEffect(target="line", line_delay=0.25, opacity=_anim_f((0.1, 0, "linear"), (0.4, 1, "linear")))
    texts = [
        dict(text="Lines on\ntheir own\nboxes", background_target="line", background_padding=(4, 0, 4, 0),
             background_corner_radius=4),
        dict(text="word pills here", background_target="word", background_padding=(3, 1, 3, 1),
             background_corner_radius=8),
        dict(text="One box\nfor all", background_target="text", background_padding=(6, 4, 6, 4),
             background_corner_radius=12),
        dict(text="Revealed\nlabels", background_target="line", background_padding=(4, 0, 4, 0),
             effects=[reveal, fade]),
    ]
    draws = [
        ngl.Text2D(font_faces=_fonts(_LATIN), font_size=18, box=_tile_box(i), halign="center", valign="center",
                   fill=_color(_WHITE), background=_color(_BLUE), **kwargs)
        for i, kwargs in enumerate(texts)
    ]
    return _canvas(cfg, *draws, duration=1.0)


def _tile_center(index: int):
    return ((index % 2) * TILE + TILE / 2, (index // 2) * TILE + TILE / 2)


def _path_stroke(path):
    return ngl.DrawPath2D(path=path, stroke=ngl.Stroke2D(paint=_color((0.35, 0.35, 0.45, 1.0)), width=1))


@test_render(tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_path(cfg: ngl.SceneCfg):
    """Text on paths: around a circle from a quarter turn before its start, one turn shown; along an open curve,
    hidden past its end, a second line along the normal; Arabic letters along an arc; a gradient following a
    rounded rectangle"""
    circle = ngl.EllipsePath2D(center=_tile_center(0), radius=(44, 44))
    turn = 2 * math.pi * 44
    curve = ngl.Path2D(svg="M134 40 C170 100 214 100 250 40")
    cx, cy = _tile_center(2)
    arc = ngl.EllipsePath2D(center=(cx, cy - 40), radius=(56, 56), start_angle=150, sweep_angle=-120)
    rounded = ngl.RectPath2D(rect=(150, 150, 84, 84), corner_radius=(20, 20, 20, 20))
    gradient = ngl.GradientPaint(color0=(0.9, 0.8, 0.1), color1=(0.1, 0.5, 0.9))
    texts = [
        dict(path=circle, text="TEXT AROUND A CIRCLE \u2022 " * 3, font_size=14, box=(-turn / 4, 0, 0, 0)),
        dict(path=curve, text="Along a curve, hidden past its end\nsecond line", font_size=13),
        dict(path=arc, text="مرحبا بالعالم", font_faces=_fonts(_ARABIC), font_size=20,
             box=(0, 0, 2 * math.pi * 56 / 3, 0), halign="center"),
        dict(path=rounded, text="Rounded corners all around", font_size=16,
             box=(0, 0, 4 * 44 + 2 * math.pi * 20, 0), halign="center", fill=gradient),
    ]
    draws = []
    for kwargs in texts:
        draws.append(_path_stroke(kwargs["path"]))
        kwargs.setdefault("font_faces", _fonts(_LATIN))
        kwargs.setdefault("fill", _color(_WHITE))
        draws.append(ngl.Text2D(**kwargs))
    return _canvas(cfg, *draws)


@test_render(keyframes=(0.2, 0.6, 1.2), tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_path_animated(cfg: ngl.SceneCfg):
    """Animated text on paths: characters rising along the normal out of their clipping window, a text turning
    around a circle across its start, a line bent into an arc, and a curve growing from its start"""
    cx, cy = _tile_center(0)
    arc = ngl.EllipsePath2D(center=(cx, cy + 24), radius=(50, 50), start_angle=180, sweep_angle=180)
    rise = ngl.Text2DEffect(
        target="char",
        char_delay=0.06,
        translate=_anim_v2((0, (0, 1), "linear"), (0.4, (0, 0), "cubic_out")),
        translate_unit="part",
        clip=True,
    )
    circle = ngl.EllipsePath2D(center=_tile_center(1), radius=(40, 40))
    turn = 2 * math.pi * 40
    spin = ngl.Text2DEffect(target="text", translate=_anim_v2((0, (0, 0), "linear"), (1.2, (turn / 2, 0), "linear")))
    bend = _anim_f((0, 0, "linear"), (1.2, 1, "quadratic_in_out"))
    line = ngl.Path2D(svg="M14 216 C48 216 80 216 114 216")
    bent = ngl.Path2D(svg="M14 216 C14 156 114 156 114 216")
    grow = _anim_f((0, 0, "linear"), (1.2, 1, "linear"))
    curve = ngl.Path2D(svg="M140 230 C150 150 230 230 244 150")
    texts = [
        dict(path=arc, text="Rising letters", font_size=18, box=(0, 0, math.pi * 50, 0), halign="center",
             effects=[rise]),
        dict(path=circle, text="SPIN AROUND", font_size=14, box=(-turn / 4, 0, turn, 0), effects=[spin]),
        dict(path=ngl.PathMorph2D(path0=line, path1=bent, ratio=bend), text="Bending", font_size=20,
             box=(0, 0, 100, 0), halign="center"),
        dict(path=ngl.TrimPath2D(path=curve, end=grow), text="Growing curve", font_size=16),
    ]
    draws = []
    for kwargs in texts:
        draws.append(_path_stroke(kwargs["path"]))
        draws.append(ngl.Text2D(font_faces=_fonts(_LATIN), fill=_color(_WHITE), **kwargs))
    return _canvas(cfg, *draws, duration=1.5)


@test_render(keyframes=(0.1, 0.6, 1.1), tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_path_spacing(cfg: ngl.SceneCfg):
    """Distances along the paths scaled from the anchors of the lines, the letters keeping their size: an arc and a
    turning ring holding 0.9 of the text length, as the circular and round layouts of Mojo; two right aligned lines
    spreading from their end; a text longer than a circle gathering into one turn"""
    cx, cy = _tile_center(0)
    radius = 48
    arc = ngl.EllipsePath2D(center=(cx, cy + 30), radius=(radius, radius), start_angle=-171, sweep_angle=162)
    ring_center = _tile_center(1)
    ring_radius = 34
    ring = ngl.EllipsePath2D(center=ring_center, radius=(ring_radius, ring_radius), start_angle=-171)
    ring_length = 2 * math.pi * ring_radius
    curve = ngl.Path2D(svg="M10 200 C40 150 90 150 118 200")
    circle = ngl.EllipsePath2D(center=_tile_center(3), radius=(36, 36), start_angle=-90)
    texts = [
        dict(path=arc, text="CIRCULAR LAYOUT", font_size=15, box=(0, 0, 0.9 * math.pi * radius, 0),
             halign="center", path_spacing=0.9),
        dict(path=ring, text="ROUND TEXT LAYOUT IS HERE", font_size=12, box=(0, 0, 0.9 * ring_length, 0),
             halign="center", path_spacing=0.9, anchor=ring_center,
             rotation=_anim_f((0, 0, "linear"), (1.2, -27, "linear"))),
        dict(path=curve, text="spacing from the end", font_size=12, box=(0, 0, 120, 0), halign="right",
             path_spacing=_anim_f((0, 0.6, "linear"), (1.2, 1.3, "linear"))),
        dict(path=circle, text="ONE TURN OF A TEXT LONGER THAN THE CIRCLE", font_size=12,
             path_spacing=_anim_f((0, 1, "linear"), (1.2, 0.6, "linear"))),
    ]
    draws = []
    for kwargs in texts:
        draws.append(_path_stroke(kwargs["path"]))
        draws.append(ngl.Text2D(font_faces=_fonts(_LATIN), fill=_color(_WHITE), **kwargs))
    return _canvas(cfg, *draws, duration=1.5)


@test_render(tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_path_background(cfg: ngl.SceneCfg):
    """Background boxes bent along the paths: a rounded line box along an arc, its ends around the end letters with
    the spacing of 0.9; a line longer than its circle making a ring; rounded word boxes along a curve, the last one
    cut across the path ends; a translucent box along a zigzag, round around the outer side of the corners, meeting on
    their bisectors inside"""
    cx, cy = _tile_center(0)
    radius = 48
    arc = ngl.EllipsePath2D(center=(cx, cy + 30), radius=(radius, radius), start_angle=-171, sweep_angle=162)
    ring_center = _tile_center(1)
    ring = ngl.EllipsePath2D(center=ring_center, radius=(30, 30), start_angle=-90)
    curve = ngl.Path2D(svg="M8 222 C40 170 70 250 100 190 C108 174 114 162 122 150")
    zigzag = ngl.Path2D(svg="M134 220 L164 190 L194 220 L224 190 L254 220")
    texts = [
        dict(path=arc, text="CIRCULAR", font_size=16, box=(0, 0, math.pi * radius, 0), halign="center",
             path_spacing=0.9, background_padding=(4, 1, 4, 1), background_corner_radius=8),
        dict(path=ring, text="ALL AROUND THE RING AND BEYOND", font_size=11, background_padding=(4, 1, 4, 1),
             background_corner_radius=4),
        dict(path=curve, text="cut at both ends of the curve", font_size=13, background_target="word",
             background_padding=(3, 0, 3, 0), background_corner_radius=5),
        dict(path=zigzag, text="zig zag zig zag zig zag", font_size=12,
             background=_color((0.15, 0.3, 0.85, 0.6)), background_padding=(2, 4, 2, 4)),
    ]
    draws = []
    for kwargs in texts:
        kwargs.setdefault("background", _color(_BLUE))
        draws.append(_path_stroke(kwargs["path"]))
        draws.append(ngl.Text2D(font_faces=_fonts(_LATIN), fill=_color(_WHITE), **kwargs))
    return _canvas(cfg, *draws)


@test_render(keyframes=(0.2, 0.6, 1.0), tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_path_background_effects(cfg: ngl.SceneCfg):
    """Background boxes moved and blurred by the effects laid out straight before they bend: word boxes growing one
    after the other along a curve; blurred line boxes of two lines around a circle, one inside the other; boxes of
    words gathering as the path spacing shrinks; letters and boxes drifting along an arc"""
    grow = ngl.Text2DEffect(layer="background", target="word", word_delay=0.2,
                            scale=_anim_v2((0, (0.2, 0.2), "linear"), (0.6, (1, 1), "linear")))
    blur = ngl.Text2DEffect(layer="background", target="line", blur=_anim_f((0, 0, "linear"), (1, 2, "linear")))
    drift = [
        ngl.Text2DEffect(layer=layer, target="line", translate=_anim_v2((0, (-30, 0), "linear"), (1, (30, 0), "linear")))
        for layer in ("glyphs", "background")
    ]
    cx, cy = _tile_center(2)
    texts = [
        dict(path=ngl.Path2D(svg="M8 90 C40 20 90 110 120 40"), text="one by one", font_size=14,
             background_target="word", background_corner_radius=5, effects=[grow]),
        dict(path=ngl.EllipsePath2D(center=_tile_center(1), radius=(46, 46), start_angle=-150, sweep_angle=300),
             text="blurred boxes of\ntwo lines", font_size=10, box=(0, 0, 240, 0), halign="center", effects=[blur]),
        dict(path=ngl.Path2D(svg="M8 200 Q64 150 120 200"), text="gather in", font_size=14, box=(0, 0, 112, 0),
             halign="center", background_target="word", background_corner_radius=4,
             path_spacing=_anim_f((0, 1.2, "linear"), (1, 0.75, "linear"))),
        dict(path=ngl.EllipsePath2D(center=(cx + 128, cy + 20), radius=(50, 50), start_angle=-170, sweep_angle=160),
             text="drift", font_size=16, box=(0, 0, 157, 0), halign="center", background_corner_radius=6,
             effects=drift),
    ]
    draws = []
    for kwargs in texts:
        draws.append(_path_stroke(kwargs["path"]))
        draws.append(ngl.Text2D(font_faces=_fonts(_LATIN), fill=_color(_WHITE), background=_color(_BLUE),
                                background_padding=(3, 1, 3, 1), **kwargs))
    return _canvas(cfg, *draws, duration=1.2)


@test_render(tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_letter_spacing_mode(cfg: ngl.SceneCfg):
    """Letter spacing split around the letters (top of each tile) or after them (bottom): a centered line half a
    spacing to the left, a right aligned line ending with its spacing, Arabic marks on their letters with the
    spacing on their left, and the same line breaks"""
    guide = _color((0.3, 0.3, 0.4, 1.0))
    texts = [
        dict(text="Center", font_size=22, halign="center"),
        dict(text="Right", font_size=22, halign="right"),
        dict(text="بَتَثَ", font_faces=_fonts(_ARABIC), font_size=22, halign="center"),
        dict(text="wrap at the same places", font_size=11, halign="center"),
    ]
    draws = []
    for i, kwargs in enumerate(texts):
        x, y, w, h = _tile_box(i)
        draws.append(ngl.DrawRect2D(rect=(x + w / 2, y, 1, h) if i != 1 else (x + w - 1, y, 1, h), fill=guide))
        kwargs.setdefault("font_faces", _fonts(_LATIN))
        for row, mode in enumerate(("split", "after")):
            box = (x, y + row * h / 2, w, h / 2)
            draws.append(ngl.Text2D(box=box, valign="center", letter_spacing=8 if i != 3 else 3, letter_spacing_mode=mode,
                                    fill=_color(_WHITE), **kwargs))
    return _canvas(cfg, *draws)


def _anim_v3(*keyframes):
    return ngl.AnimatedVec3([ngl.AnimKeyFrameVec3(t, v, easing) for t, v, easing in keyframes])


@test_render(keyframes=(0.1, 0.4, 0.7, 1.4), tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_effect_colors(cfg: ngl.SceneCfg):
    """Letters colorized from red to blue one after the other as they fade in, the emoji kept; outlines of
    words turning green and opaque over a faint fill; a gradient tinted line by line under a half tinted
    stroke; two effects over each other"""
    colorize = ngl.Text2DEffect(
        target="char",
        char_delay=0.1,
        fill_color=_anim_v3((0, (1, 0, 0), "linear"), (0.6, (0, 0, 1), "linear")),
        fill_color_mix=1,
        fill_opacity=_anim_f((0, 0, "linear"), (0.3, 1, "linear")),
    )
    outline = ngl.Text2DEffect(
        target="word",
        word_delay=0.4,
        fill_opacity=0.3,
        stroke_color=_anim_v3((0, (1, 1, 1), "linear"), (0.5, (0.1, 0.9, 0.2), "linear")),
        stroke_color_mix=1,
        stroke_opacity=_anim_f((0, 0.2, "linear"), (0.5, 1, "linear")),
    )
    tint = ngl.Text2DEffect(
        target="line",
        line_delay=0.3,
        fill_color=(1.0, 0.9, 0.2),
        fill_color_mix=_anim_f((0, 0, "linear"), (0.5, 0.8, "linear")),
        stroke_color=(0.9, 0.1, 0.6),
        stroke_color_mix=0.5,
        stroke_opacity=0.6,
    )
    half_red = ngl.Text2DEffect(fill_color=(1, 0, 0), fill_color_mix=0.5, fill_opacity=0.6)
    to_blue = ngl.Text2DEffect(
        target="char",
        char_delay=0.15,
        fill_color=(0, 0, 1),
        fill_color_mix=_anim_f((0, 0, "linear"), (0.4, 1, "linear")),
        fill_opacity=0.8,
    )
    gradient = ngl.LinearGradientPaint(
        stops=[ngl.ColorStop(0, (0.1, 0.5, 0.9)), ngl.ColorStop(1, (0.9, 0.3, 0.6))], start=(0, 0), end=(1, 1)
    )
    stroke = ngl.Stroke2D(paint=_color(_WHITE), width=2, join="round")
    thin_stroke = ngl.Stroke2D(paint=_color(_WHITE), width=1, join="round")
    texts = [
        dict(text="Hi \U0001F389", font_faces=_fonts(_LATIN, _EMOJI), font_size=36, effects=[colorize]),
        dict(text="two\nwords", fill=_color(_RED), stroke=stroke, effects=[outline]),
        dict(text="one\ntwo", font_size=38, fill=gradient, stroke=thin_stroke, effects=[tint]),
        dict(text="Mix", font_size=44, effects=[half_red, to_blue]),
    ]
    draws = [
        ngl.Text2D(
            box=_tile_box(i),
            halign="center",
            valign="center",
            **{"font_faces": _fonts(_LATIN), "font_size": 30, "fill": _color(_WHITE), **kwargs},
        )
        for i, kwargs in enumerate(texts)
    ]
    return _canvas(cfg, *draws, duration=1.5)


@test_render(keyframes=(0.1, 0.4, 1.0), tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_effect_colors_background(cfg: ngl.SceneCfg):
    """Word pills turning yellow one after the other under letters keeping their color; translucent line
    boxes, straight and premultiplied, tinted and faded at rest, the stroke colors doing nothing on them"""
    pills = ngl.Text2DEffect(
        layer="background",
        target="word",
        word_delay=0.2,
        fill_color=_anim_v3((0, (0.15, 0.3, 0.85), "linear"), (0.4, (0.95, 0.8, 0.1), "linear")),
        fill_color_mix=1,
    )
    boxes = ngl.Text2DEffect(
        layer="background",
        target="line",
        fill_color=(0.1, 0.8, 0.3),
        fill_color_mix=0.5,
        fill_opacity=_anim_f((0, 1, "linear"), (1, 0.5, "linear")),
        stroke_color=(1, 0, 0),
        stroke_color_mix=1,
        stroke_opacity=0,
    )
    straight = _color((0.85, 0.2, 0.2, 0.6))
    premultiplied = ngl.ColorPaint(color=(0.51, 0.12, 0.12, 0.6), premult=False)
    texts = [
        dict(text="word pills turning", box=(8, 8, 240, 112), background=_color(_BLUE), background_target="word",
             background_padding=(3, 1, 3, 1), background_corner_radius=8, effects=[pills]),
        dict(text="straight\nboxes", box=(8, 136, 112, 112), background=straight, effects=[boxes]),
        dict(text="premult\nboxes", box=(136, 136, 112, 112), background=premultiplied, effects=[boxes]),
    ]
    draws = [
        ngl.Text2D(font_faces=_fonts(_LATIN), font_size=22, halign="center", valign="center", fill=_color(_WHITE),
                   **{"background_padding": (4, 0, 4, 0), **kwargs})
        for kwargs in texts
    ]
    return _canvas(cfg, *draws, duration=1.0)


@test_render(tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_effect_colors_foreground(cfg: ngl.SceneCfg):
    """Color glyphs of layers painted with the foreground color under effects recoloring and fading the fill: the
    foreground layers follow the letter, the other layers keep their colors"""
    gradient = ngl.LinearGradientPaint(
        start=(0, 0),
        end=(1, 0),
        stops=[ngl.ColorStop(position=0.0, color=_WHITE[:3]), ngl.ColorStop(position=1.0, color=_RED[:3])],
    )
    effects = [
        [ngl.Text2DEffect(fill_color=_BLUE[:3], fill_color_mix=1)],
        [ngl.Text2DEffect(target="char", fill_color=(0.95, 0.8, 0.1), fill_color_mix=0.5)],
        [ngl.Text2DEffect(target="char", fill_opacity=0.4)],
        [ngl.Text2DEffect(fill_color=(0.1, 0.8, 0.3), fill_color_mix=0.5), ngl.Text2DEffect(fill_opacity=0.7)],
    ]
    draws = [
        ngl.Text2D(
            text="A\uE100\uE101",
            font_faces=_fonts(_LATIN, _COLR_FOREGROUND),
            font_size=36,
            box=_tile_box(i),
            halign="center",
            valign="center",
            fill=gradient if i == 3 else _color(_RED),
            effects=effects[i],
        )
        for i in range(4)
    ]
    return _canvas(cfg, *draws)


def _get_effect_colors_live_function():
    effect = ngl.Text2DEffect(target="word")
    text = ngl.Text2D(
        text="live colors",
        font_faces=_fonts(_LATIN),
        font_size=44,
        box=(8, 8, 240, 240),
        halign="center",
        valign="center",
        fill=_color(_WHITE),
        stroke=ngl.Stroke2D(paint=_color(_BLUE), width=1),
        effects=[effect],
    )

    def change(t_id: int):
        if t_id == 1:
            effect.set_fill_color(1, 0.5, 0)
            effect.set_fill_color_mix(1)
        elif t_id == 2:
            effect.set_fill_opacity(0.4)
            effect.set_stroke_color(1, 1, 0)
            effect.set_stroke_color_mix(0.5)
        elif t_id == 3:
            effect.set_stroke_opacity(0)
            effect.set_fill_color_mix(0)

    @test_render(
        keyframes=(0, 0, 0, 0),
        keyframes_callback=change,
        exercise_serialization=False,
        tolerance=1,
        diff_threshold=0.003,
    )
    @ngl.scene(width=W, height=H)
    def text2d_effect_colors_live(cfg: ngl.SceneCfg):
        """Colors of an effect changed live: recolored fill, faded fill under a half recolored stroke, stroke
        hidden and fill color back"""
        return _canvas(cfg, text)

    return text2d_effect_colors_live


text2d_effect_colors_live = _get_effect_colors_live_function()


def _appear(**kwargs):
    return ngl.Text2DEffect(
        opacity=_anim_f((0, 0, "linear"), (0.15, 1, "linear")),
        translate=_anim_v2((0, (0, 0.5), "linear"), (0.15, (0, 0), "quadratic_out")),
        translate_unit="part",
        **kwargs,
    )


@test_render(keyframes=(0.1, 0.3, 0.5, 0.8), tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_effect_part_starts(cfg: ngl.SceneCfg):
    """Explicit start times: letters from the center outwards, the first two words listed and the others
    delayed, listed times shuffled"""
    nb_chars = len("outwards")
    center = (nb_chars - 1) / 2
    outwards = [0.6 * ((i - center) / center) ** 2 for i in range(nb_chars)]
    texts = [
        dict(text="outwards", effects=[_appear(target="char", part_starts=outwards)]),
        dict(text="one two three four", effects=[_appear(target="word", part_starts=[0.6, 0], word_delay=0.2)]),
        dict(
            text="shuffled",
            effects=[_appear(target="char", part_starts=[i * 0.08 for i in range(8)], shuffle="text", shuffle_seed=3)],
        ),
    ]
    draws = [
        ngl.Text2D(font_faces=_fonts(_LATIN), font_size=26, box=(8, 8 + i * 84, 240, 72), halign="center",
                   valign="center", fill=_color(_WHITE), **kwargs)
        for i, kwargs in enumerate(texts)
    ]
    return _canvas(cfg, *draws, duration=1.0)


def _get_effect_part_starts_live_function():
    effect = ngl.Text2DEffect(target="word", word_delay=0.3, opacity=_anim_f((0, 0, "linear"), (0.01, 1, "linear")))
    text = ngl.Text2D(
        text="one two three",
        font_faces=_fonts(_LATIN),
        font_size=30,
        box=(8, 8, 240, 240),
        halign="center",
        valign="center",
        fill=_color(_WHITE),
        effects=[effect],
    )

    def change(t_id: int):
        if t_id == 1:
            effect.add_part_starts(0.5)
        elif t_id == 2:
            effect.add_part_starts(0.1, 0)
        elif t_id == 3:
            effect._param_swap_elem("part_starts", 0, 2)

    @test_render(
        keyframes=(0.4, 0.4, 0.4, 0.4),
        keyframes_callback=change,
        exercise_serialization=False,
        tolerance=1,
        diff_threshold=0.003,
    )
    @ngl.scene(width=W, height=H)
    def text2d_effect_part_starts_live(cfg: ngl.SceneCfg):
        """Start times added and swapped live: the delays, the first word started later, all the words
        listed, the first and last times exchanged"""
        return _canvas(cfg, text)

    return text2d_effect_part_starts_live


def _get_effect_word_delays_live_function():
    effect = ngl.Text2DEffect(target="word", word_delay=0.3, opacity=_anim_f((0, 0, "linear"), (0.01, 1, "linear")))
    text = ngl.Text2D(
        text="one two three",
        font_faces=_fonts(_LATIN),
        font_size=30,
        box=(8, 8, 240, 240),
        halign="center",
        valign="center",
        fill=_color(_WHITE),
        effects=[effect],
    )

    def change(t_id: int):
        if t_id == 1:
            effect.add_word_delays(0.05)
        elif t_id == 2:
            effect.add_word_delays(0.5)
        elif t_id == 3:
            effect._param_swap_elem("word_delays", 0, 1)

    @test_render(
        keyframes=(0.4, 0.4, 0.4, 0.4),
        keyframes_callback=change,
        exercise_serialization=False,
        tolerance=1,
        diff_threshold=0.003,
    )
    @ngl.scene(width=W, height=H)
    def text2d_effect_word_delays_live(cfg: ngl.SceneCfg):
        """Word delays added and swapped live: the word delay, every word shown, the last word delayed, the two
        delays exchanged"""
        return _canvas(cfg, text)

    return text2d_effect_word_delays_live


text2d_effect_word_delays_live = _get_effect_word_delays_live_function()


text2d_effect_part_starts_live = _get_effect_part_starts_live_function()


@test_render(keyframes=(0.1, 0.3, 0.5, 1.0), tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_effect_parts(cfg: ngl.SceneCfg):
    """Selected parts: even and odd lines sliding in from opposite sides, highlighted words fading in at their
    times among all the words, every other word pill recolored, selected letters shuffled with an index past
    the last one"""
    yellow = (0.95, 0.8, 0.1)

    def slide(x, parts):
        translate = _anim_v2((0, (x, 0), "linear"), (0.3, (0, 0), "quadratic_out"))
        return ngl.Text2DEffect(target="line", parts=parts, line_delay=0.15, translate=translate)

    highlight = ngl.Text2DEffect(
        target="word",
        parts=[1, 3],
        word_delay=0.2,
        fill_color=yellow,
        fill_color_mix=1,
        opacity=_anim_f((0, 0, "linear"), (0.15, 1, "linear")),
    )
    pills = ngl.Text2DEffect(
        layer="background",
        target="word",
        parts=[0, 2],
        word_delay=0.2,
        fill_color=yellow,
        fill_color_mix=_anim_f((0, 0, "linear"), (0.2, 1, "linear")),
    )
    letters = _appear(target="char", parts=[0, 2, 4, 6, 99], char_delay=0.1, shuffle="text", shuffle_seed=3)
    texts = [
        dict(text="one\ntwo\nthree\nfour", effects=[slide(-30, [0, 2]), slide(30, [1, 3])]),
        dict(text="the quick brown fox", effects=[highlight]),
        dict(text="pills one two three", background=_color(_BLUE), background_target="word",
             background_padding=(3, 1, 3, 1), background_corner_radius=6, effects=[pills]),
        dict(text="shuffled", font_size=24, effects=[letters]),
    ]
    draws = [
        ngl.Text2D(font_faces=_fonts(_LATIN), box=_tile_box(i), halign="center", valign="center",
                   fill=_color(_WHITE), **{"font_size": 18, **kwargs})
        for i, kwargs in enumerate(texts)
    ]
    return _canvas(cfg, *draws, duration=1.0)


def _get_effect_parts_live_function():
    effect = ngl.Text2DEffect(target="word", fill_color=(0.95, 0.3, 0.2), fill_color_mix=1)
    text = ngl.Text2D(
        text="one two three",
        font_faces=_fonts(_LATIN),
        font_size=30,
        box=(8, 8, 240, 240),
        halign="center",
        valign="center",
        fill=_color(_WHITE),
        effects=[effect],
    )

    def change(t_id: int):
        if t_id == 1:
            effect.add_parts(2)
        elif t_id == 2:
            effect.add_parts(0, 9)
        elif t_id == 3:
            effect.set_target("char")

    @test_render(
        keyframes=(0, 0, 0, 0),
        keyframes_callback=change,
        exercise_serialization=False,
        tolerance=1,
        diff_threshold=0.003,
    )
    @ngl.scene(width=W, height=H)
    def text2d_effect_parts_live(cfg: ngl.SceneCfg):
        """Selection changed live: all the words, the last word, the first and last words with an index past
        the last word, the same indices as characters"""
        return _canvas(cfg, text)

    return text2d_effect_parts_live


text2d_effect_parts_live = _get_effect_parts_live_function()


@test_render(tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_effect_blur(cfg: ngl.SceneCfg):
    """Blurred fills: a pixel, a few pixels, the variances of two effects adding up, and color glyphs (bitmap,
    layers painted with the foreground color) next to a letter"""
    texts = [
        dict(text="Rag&", font_size=40, effects=[ngl.Text2DEffect(blur=1)]),
        dict(text="Rag&", font_size=40, effects=[ngl.Text2DEffect(blur=3)]),
        dict(text="Rag&", font_size=40, effects=[ngl.Text2DEffect(blur=3), ngl.Text2DEffect(blur=4)]),
        dict(text="A\U0001F600", font_size=36, effects=[ngl.Text2DEffect(blur=2)]),
    ]
    draws = [
        ngl.Text2D(font_faces=_fonts(_LATIN, _EMOJI, _COLR_FOREGROUND), box=_tile_box(i), halign="center",
                   valign="center", fill=_color(_RED if i == 3 else _WHITE), **kwargs)
        for i, kwargs in enumerate(texts)
    ]
    return _canvas(cfg, *draws)


@test_render(keyframes=(0.2, 0.5, 0.8, 1.4), tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_effect_blur_animated(cfg: ngl.SceneCfg):
    """Characters coming into focus one after the other, scaling down as they do"""
    focus = ngl.Text2DEffect(
        target="char",
        char_delay=0.08,
        blur=_anim_f((0, 12, "linear"), (0.6, 0, "quadratic_out")),
        opacity=_anim_f((0, 0, "linear"), (0.3, 1, "linear")),
        scale=_anim_v2((0, (1.6, 1.6), "linear"), (0.6, (1, 1), "quadratic_out")),
    )
    text = ngl.Text2D(
        text="Focus\nin turn",
        font_faces=_fonts(_LATIN),
        font_size=44,
        box=(8, 8, W - 16, H - 16),
        halign="center",
        valign="center",
        fill=_color(_WHITE),
        effects=[focus],
    )
    return _canvas(cfg, text, duration=1.5)


@test_render(tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_effect_blur_background(cfg: ngl.SceneCfg):
    """Blurred background boxes of the words, rounded or not, under sharp letters, and the letters blurred
    over sharp boxes"""
    boxes = ngl.Text2DEffect(layer="background", target="word", blur=3)
    letters = ngl.Text2DEffect(blur=2)
    texts = [
        dict(text="soft pills", background_corner_radius=8, effects=[boxes]),
        dict(text="soft boxes", background_corner_radius=0, effects=[boxes]),
        dict(text="sharp pills", background_corner_radius=8, effects=[letters]),
        dict(text="both soft", background_corner_radius=8, effects=[boxes, letters]),
    ]
    draws = [
        ngl.Text2D(font_faces=_fonts(_LATIN), font_size=22, box=_tile_box(i), halign="center", valign="center",
                   fill=_color(_WHITE), background=_color(_BLUE), background_target="word",
                   background_padding=(4, 2, 4, 2), **kwargs)
        for i, kwargs in enumerate(texts)
    ]
    return _canvas(cfg, *draws)


@test_render(tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_effect_squashed_background(cfg: ngl.SceneCfg):
    """Background boxes the effects scale unevenly, their edges anti-aliased over a pixel on every side: rounded
    boxes of the words squashed into strips, boxes of the lines squashed into bars, squashed and turned, squashed
    and blurred"""
    texts = [
        ("flat pills", "word", 8, dict(scale=(1, 0.15))),
        ("thin\nbars", "line", 0, dict(scale=(0.08, 1))),
        ("turned", "word", 6, dict(scale=(1, 0.2), rotation=20)),
        ("soft flat", "word", 8, dict(scale=(1, 0.2), blur=1)),
    ]
    draws = [
        ngl.Text2D(text=text, font_faces=_fonts(_LATIN), font_size=22, box=_tile_box(i), halign="center",
                   valign="center", fill=_color(_WHITE), background=_color(_BLUE), background_target=target,
                   background_padding=(4, 2, 4, 2), background_corner_radius=radius,
                   effects=[ngl.Text2DEffect(layer="background", target=target, **effect)])
        for i, (text, target, radius, effect) in enumerate(texts)
    ]
    return _canvas(cfg, *draws)


@test_render(tolerance=1, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def text2d_effect_blur_stroke(cfg: ngl.SceneCfg):
    """Blurred strokes: centered with round joins over a fill, inside, outside with miter joins, and a thin stroke
    with bevel joins"""
    blur = ngl.Text2DEffect(blur=1.5)
    texts = [
        dict(text="Rag", fill=_color(_BLUE), stroke=ngl.Stroke2D(paint=_color(_WHITE), width=3, join="round")),
        dict(text="Rag", stroke=ngl.Stroke2D(paint=_color(_WHITE), width=4, alignment="inside")),
        dict(text="AVM", stroke=ngl.Stroke2D(paint=_color(_WHITE), width=3, alignment="outside", join="miter")),
        dict(text="AVW", stroke=ngl.Stroke2D(paint=_color(_WHITE), width=1, join="bevel")),
    ]
    draws = [
        ngl.Text2D(font_faces=_fonts(_LATIN), font_size=40, box=_tile_box(i), halign="center", valign="center",
                   effects=[blur], **kwargs)
        for i, kwargs in enumerate(texts)
    ]
    return _canvas(cfg, *draws)
