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

import pynopegl as ngl
from pynopegl_utils.misc import load_media
from pynopegl_utils.tests.cmp_render import test_render

W, H = 256, 256
TILE = 128

_RED = (0.85, 0.2, 0.2, 1.0)
_BLUE = (0.15, 0.3, 0.85, 1.0)
_GREEN = (0.2, 0.7, 0.3, 1.0)
_WHITE = (1.0, 1.0, 1.0, 1.0)

_PENTAGRAM = "M64 8 L101 116 L8 48 L120 48 L27 116 Z"
_CONCENTRIC = "M64 12 A52 52 0 1 1 63.99 12 Z M64 36 A28 28 0 1 1 63.99 36 Z"
_HEART = "M64 116 C16 80 6 46 34 30 C50 21 60 30 64 42 C68 30 78 21 94 30 C122 46 112 80 64 116 Z"
_ZIGZAG = "M16 104 L40 24 L64 104 L88 24 L112 104"


def _color(color):
    return ngl.ColorPaint(color=color)


def _canvas(cfg: ngl.SceneCfg, *children, duration: float = 1.0):
    cfg.duration = duration
    bg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=_color((0.1, 0.1, 0.15, 1.0)))
    return ngl.Canvas2D(width=W, height=H, children=[bg, *children])


def _tile(index: int):
    """Translation of the tile index of a 2x2 grid, in tile-local coordinates"""
    return ((index % 2) * TILE, (index // 2) * TILE)


def _stroke(color=_BLUE, width=8.0, **kwargs):
    return ngl.Stroke2D(paint=_color(color), width=width, **kwargs)


@test_render()
@ngl.scene(width=W, height=H)
def drawpath2d_shapes(cfg: ngl.SceneCfg):
    """Parametric shapes and SVG path data, every command"""
    paths = [
        ngl.RectPath2D(rect=(12, 20, 104, 88), corner_radius=(0, 12, 32, 120)),
        ngl.EllipsePath2D(center=(64, 64), radius=(52, 40), start_angle=-30, sweep_angle=240, arc_mode="pie"),
        ngl.PolystarPath2D(
            center=(64, 64), points=6, outer_radius=56, inner_radius=28, outer_roundness=0.4, inner_roundness=0.8
        ),
        ngl.Path2D(svg="M10 64 Q30 4 64 30 T118 30 L118 70 C100 120 70 70 50 110 S20 90 10 100 A20 30 15 0 1 10 64 Z"),
    ]
    draws = [ngl.DrawPath2D(path=path, fill=_color(_RED), translate=_tile(i)) for i, path in enumerate(paths)]
    return _canvas(cfg, *draws)


@test_render()
@ngl.scene(width=W, height=H)
def drawpath2d_fill_rules(cfg: ngl.SceneCfg):
    """Nonzero and even-odd fill rules on self-intersecting and nested contours"""
    draws = []
    for i, (svg, rule) in enumerate(
        [(_PENTAGRAM, "nonzero"), (_PENTAGRAM, "evenodd"), (_CONCENTRIC, "nonzero"), (_CONCENTRIC, "evenodd")]
    ):
        draws.append(ngl.DrawPath2D(path=ngl.Path2D(svg=svg), fill=_color(_GREEN), fill_rule=rule, translate=_tile(i)))
    return _canvas(cfg, *draws)


@test_render()
@ngl.scene(width=W, height=H)
def drawpath2d_stroke_caps_joins(cfg: ngl.SceneCfg):
    """Caps and joins of open contours, miter limit, zero-length contours"""
    draws = [
        ngl.DrawPath2D(path=ngl.Path2D(svg=_ZIGZAG), stroke=_stroke(width=10, cap="butt", join="miter"), translate=_tile(0)),
        ngl.DrawPath2D(path=ngl.Path2D(svg=_ZIGZAG), stroke=_stroke(width=10, cap="round", join="round"), translate=_tile(1)),
        ngl.DrawPath2D(path=ngl.Path2D(svg=_ZIGZAG), stroke=_stroke(width=10, cap="square", join="bevel"), translate=_tile(2)),
        ngl.DrawPath2D(
            path=ngl.Path2D(svg="M8 20 L120 32 L8 44 M8 70 L100 82 L8 94"),
            stroke=_stroke(width=8, join="miter", miter_limit=12),
            translate=_tile(3),
        ),
        ngl.DrawPath2D(
            path=ngl.Path2D(svg="M24 112 Z M64 112 L64 112 M104 112 Z"),
            stroke=_stroke(_WHITE, width=12, cap="round"),
            translate=_tile(3),
        ),
    ]
    return _canvas(cfg, *draws)


@test_render()
@ngl.scene(width=W, height=H)
def drawpath2d_stroke_alignment(cfg: ngl.SceneCfg):
    """Inside, centered and outside strokes over the fill, and a stroke wider than the curvature"""
    star = dict(center=(64, 64), points=5, outer_radius=48, inner_radius=20)
    draws = [
        ngl.DrawPath2D(
            path=ngl.PolystarPath2D(**star), fill=_color(_RED), stroke=_stroke(alignment=alignment), translate=_tile(i)
        )
        for i, alignment in enumerate(("inside", "center", "outside"))
    ]
    draws.append(
        ngl.DrawPath2D(
            path=ngl.EllipsePath2D(center=(64, 64), radius=(8, 8)),
            stroke=_stroke(width=80),
            translate=_tile(3),
        )
    )
    return _canvas(cfg, *draws)


@test_render(tolerance=2)
@ngl.scene(width=W, height=H)
def drawpath2d_paints(cfg: ngl.SceneCfg):
    """Paints mapped onto the path bounds or a fixed paint_rect, on fills and strokes"""
    gradient = dict(color0=(0.9, 0.8, 0.1), color1=(0.1, 0.3, 0.9), pos0=(0, 0), pos1=(1, 1))
    texture = ngl.Texture2D(data_src=ngl.Media(filename=load_media("city").filename))
    draws = [
        ngl.DrawPath2D(path=ngl.Path2D(svg=_HEART), fill=ngl.GradientPaint(**gradient), translate=_tile(0)),
        ngl.DrawPath2D(
            path=ngl.Path2D(svg=_HEART),
            fill=ngl.GradientPaint(**gradient),
            paint_rect=(0, 0, 256, 128),
            translate=_tile(1),
        ),
        ngl.DrawPath2D(
            path=ngl.PolystarPath2D(center=(64, 64), points=7, outer_radius=58, inner_radius=36),
            fill=ngl.TexturePaint(texture=texture, scaling="fill"),
            translate=_tile(2),
        ),
        ngl.DrawPath2D(
            path=ngl.Path2D(svg=_ZIGZAG),
            stroke=ngl.Stroke2D(paint=ngl.GradientPaint(**gradient), width=14, join="round", cap="round"),
            translate=_tile(3),
        ),
    ]
    return _canvas(cfg, *draws)


@test_render(keyframes=4)
@ngl.scene(width=W, height=H)
def drawpath2d_animated(cfg: ngl.SceneCfg):
    """Animated geometry and stroke width: rebuilt on change, the fill kept when only the stroke changes"""
    duration = 4.0

    def anim(cls_kf, cls_anim, values):
        times = [i * duration / (len(values) - 1) for i in range(len(values))]
        return cls_anim([cls_kf(t, v) for t, v in zip(times, values)])

    rect = anim(ngl.AnimKeyFrameVec4, ngl.AnimatedVec4, [(40, 40, 48, 48), (12, 24, 104, 80), (24, 12, 80, 104)])
    radius = anim(ngl.AnimKeyFrameVec4, ngl.AnimatedVec4, [(0, 0, 0, 0), (40, 0, 40, 0), (8, 30, 8, 30)])
    sweep = anim(ngl.AnimKeyFrameFloat, ngl.AnimatedFloat, [10.0, 359.0])
    points = anim(ngl.AnimKeyFrameFloat, ngl.AnimatedFloat, [3.0, 9.9])
    rotation = anim(ngl.AnimKeyFrameFloat, ngl.AnimatedFloat, [0.0, 90.0])
    width = anim(ngl.AnimKeyFrameFloat, ngl.AnimatedFloat, [2.0, 24.0])
    draws = [
        ngl.DrawPath2D(path=ngl.RectPath2D(rect=rect, corner_radius=radius), fill=_color(_RED), translate=_tile(0)),
        ngl.DrawPath2D(
            path=ngl.EllipsePath2D(center=(64, 64), radius=(52, 44), start_angle=-90, sweep_angle=sweep),
            stroke=_stroke(width=12, cap="round"),
            translate=_tile(1),
        ),
        ngl.DrawPath2D(
            path=ngl.PolystarPath2D(center=(64, 64), points=points, outer_radius=54, inner_radius=26, rotation=rotation),
            fill=_color(_GREEN),
            translate=_tile(2),
        ),
        ngl.DrawPath2D(
            path=ngl.Path2D(svg=_ZIGZAG),
            fill=_color(_RED),
            stroke=_stroke(width=width, join="round"),
            translate=_tile(3),
        ),
    ]
    return _canvas(cfg, *draws, duration=duration)


@test_render()
@ngl.scene(width=W, height=H)
def drawpath2d_transform_clip(cfg: ngl.SceneCfg):
    """Node transform around the anchor, rounded clip and opacity"""
    heart = ngl.Path2D(svg=_HEART)
    draws = [
        ngl.DrawPath2D(
            path=heart,
            fill=_color(_RED),
            stroke=_stroke(width=6, join="round"),
            translate=(70, 60),
            rotation=25,
            scale=(1.2, 0.9),
            anchor=(64, 64),
        ),
        ngl.DrawPath2D(
            path=heart,
            fill=_color(_GREEN),
            translate=(0, 128),
            clip_rect=(16, 16, 96, 80),
            clip_corner_radius=(24, 24),
            opacity=0.6,
        ),
    ]
    return _canvas(cfg, *draws)


def _spiral(nb_points: int, cx: float, cy: float, turns: float, r0: float, r1: float) -> str:
    data = []
    for i in range(nb_points):
        t = i / (nb_points - 1)
        angle = t * math.tau * turns
        r = r0 + (r1 - r0) * t
        data.append(f"{'M' if i == 0 else 'L'}{cx + r * math.cos(angle):.3f} {cy + r * math.sin(angle):.3f}")
    return " ".join(data)


@test_render()
@ngl.scene(width=W, height=H)
def drawpath2d_dense(cfg: ngl.SceneCfg):
    """Thousands of curves: fill and stroke data spanning several texture rows"""
    spiral = _spiral(3000, 128, 128, 10, 8, 120)
    return _canvas(
        cfg,
        ngl.DrawPath2D(path=ngl.Path2D(svg=spiral + " Z"), fill=_color(_RED), fill_rule="evenodd"),
        ngl.DrawPath2D(path=ngl.Path2D(svg=spiral), stroke=_stroke(_WHITE, width=1.5)),
    )


def _starburst(cx: float, cy: float, inner_radius: float, outer_radius: float, nb_rays: int):
    """Thin rays narrowing toward the center"""
    svg = ""
    for i in range(nb_rays):
        a0 = 2 * math.pi * i / nb_rays
        a1 = a0 + math.pi / nb_rays
        corners = ((inner_radius, a0), (outer_radius, a0), (outer_radius, a1), (inner_radius, a1))
        points = [(r * math.cos(a), r * math.sin(a)) for r, a in corners]
        svg += "M" + " L".join(f"{cx + x:.3f} {cy + y:.3f}" for x, y in points) + " Z "
    return svg


@test_render()
@ngl.scene(width=W, height=H)
def drawpath2d_supersample(cfg: ngl.SceneCfg):
    """Fills without (left) and with (right) supersampling: thin rays narrowing toward the center and small shapes"""
    draws = []
    for col, supersample in enumerate((False, True)):
        starburst = ngl.Path2D(svg=_starburst(64, 64, 3, 58, 40))
        draws.append(ngl.DrawPath2D(path=starburst, fill=_color(_WHITE), supersample=supersample, translate=_tile(col)))
        x, y = _tile(2 + col)
        for j in range(4):
            for i in range(4):
                scale = 0.08 + 0.03 * j
                draws.append(
                    ngl.DrawPath2D(
                        path=ngl.Path2D(svg=_HEART if (i + j) % 2 == 0 else _PENTAGRAM),
                        fill=_color(_WHITE),
                        supersample=supersample,
                        scale=(scale, scale),
                        translate=(x + 32 * i - 48, y + 32 * j - 48),
                    )
                )
    return _canvas(cfg, *draws)

def _stop(position, color, opacity=1.0):
    return ngl.ColorStop(position=position, color=color[:3], opacity=opacity)


@test_render(keyframes=(0.0, 1.0))
@ngl.scene(width=W, height=H)
def drawpath2d_gradients(cfg: ngl.SceneCfg):
    """Gradient paints: linear with a hard stop and an animated color, radial reflected, sweep, linear repeated
    fading out"""
    animated = ngl.AnimatedVec3([ngl.AnimKeyFrameVec3(0, _GREEN[:3]), ngl.AnimKeyFrameVec3(1, _WHITE[:3])])
    paints = [
        ngl.LinearGradientPaint(
            start=(0, 0),
            end=(1, 1),
            stops=[
                _stop(0.0, _RED),
                _stop(0.4, _RED),
                _stop(0.4, _BLUE),
                ngl.ColorStop(position=1.0, color=animated),
            ],
            linear=False,
        ),
        ngl.RadialGradientPaint(
            radius=(0.25, 0.25), spread="reflect", stops=[_stop(0.0, _RED), _stop(0.5, _WHITE), _stop(1.0, _BLUE)]
        ),
        ngl.SweepGradientPaint(
            start_angle=-90,
            end_angle=270,
            stops=[_stop(i / 4, c) for i, c in enumerate((_RED, _GREEN, _BLUE, _WHITE, _RED))],
        ),
        ngl.LinearGradientPaint(
            end=(0.25, 0.5), spread="repeat", stops=[_stop(0.0, _WHITE), _stop(1.0, _BLUE, opacity=0.0)]
        ),
    ]
    rounded = ngl.RectPath2D(rect=(8, 8, 112, 112), corner_radius=(20, 20, 20, 20))
    draws = [ngl.DrawPath2D(path=rounded, fill=paint, translate=_tile(i)) for i, paint in enumerate(paints)]
    return _canvas(cfg, *draws)


@test_render(keyframes=(0.0, 0.3, 0.6, 1.0))
@ngl.scene(width=W, height=H)
def drawpath2d_trim(cfg: ngl.SceneCfg):
    """Trimmed paths: an open curve revealed, a closed shape trimmed across its start, each contour or the
    contours one after the other"""
    reveal = ngl.AnimatedFloat([ngl.AnimKeyFrameFloat(0, 0), ngl.AnimKeyFrameFloat(1, 1)])
    curve = ngl.Path2D(svg="M12 100 C30 10 60 120 80 50 S110 20 116 80")
    rounded = ngl.RectPath2D(rect=(16, 24, 96, 80), corner_radius=(24, 24, 24, 24))
    circles = ngl.Path2D(svg="M64 20 A44 44 0 1 1 63.99 20 Z M64 44 A20 20 0 1 1 63.99 44 Z")
    paths = [
        ngl.TrimPath2D(path=curve, end=reveal),
        ngl.TrimPath2D(path=rounded, start=0.0, end=0.35, offset=ngl.AnimatedFloat(
            [ngl.AnimKeyFrameFloat(0, 0.7), ngl.AnimKeyFrameFloat(1, 1.4)])),
        ngl.TrimPath2D(path=circles, end=reveal, mode="contour"),
        ngl.TrimPath2D(path=circles, end=reveal),
    ]
    draws = [
        ngl.DrawPath2D(path=path, stroke=_stroke(width=6, cap="round", join="round"), translate=_tile(i))
        for i, path in enumerate(paths)
    ]
    return _canvas(cfg, *draws)


@test_render(keyframes=(0.0, 0.5))
@ngl.scene(width=W, height=H)
def drawpath2d_dash(cfg: ngl.SceneCfg):
    """Dashed paths: a moving pattern on a curve, a closed shape dashed across its start, dots of no length
    with round caps, and a dashed trim"""
    flow = ngl.AnimatedFloat([ngl.AnimKeyFrameFloat(0, 0), ngl.AnimKeyFrameFloat(1, 40)])
    curve = ngl.Path2D(svg="M12 100 C30 10 60 120 80 50 S110 20 116 80")
    rounded = ngl.RectPath2D(rect=(16, 24, 96, 80), corner_radius=(24, 24, 24, 24))
    paths = [
        ngl.DashPath2D(path=curve, intervals=(16, 8, 4, 8), offset=flow),
        ngl.DashPath2D(path=rounded, intervals=(30, 14), offset=-10),
        ngl.DashPath2D(path=ngl.Path2D(svg=_ZIGZAG), intervals=(0, 12)),
        ngl.DashPath2D(path=ngl.TrimPath2D(path=ngl.Path2D(svg=_CONCENTRIC), end=0.8), intervals=(10,)),
    ]
    caps = ["butt", "square", "round", "round"]
    draws = [
        ngl.DrawPath2D(path=path, stroke=_stroke(width=6, cap=cap, join="round"), translate=_tile(i))
        for i, (path, cap) in enumerate(zip(paths, caps))
    ]
    return _canvas(cfg, *draws)


@test_render(keyframes=(0.0, 0.5, 1.0))
@ngl.scene(width=W, height=H)
def drawpath2d_follow(cfg: ngl.SceneCfg):
    """Shapes following paths: oriented along a curve, upright around a circle, along the dashes of a path, and
    along an arc growing, its length measured again"""
    progress = ngl.AnimatedFloat([ngl.AnimKeyFrameFloat(0, 0), ngl.AnimKeyFrameFloat(1, 1)])
    sweep = ngl.AnimatedFloat([ngl.AnimKeyFrameFloat(0, 90), ngl.AnimKeyFrameFloat(1, 300)])
    arrow = ngl.Path2D(svg="M-10 -8 L12 0 L-10 8 Z")
    paths = [
        ngl.Path2D(svg="M12 100 C30 10 60 120 80 50 S110 20 116 80"),
        ngl.EllipsePath2D(center=(64, 64), radius=(44, 44)),
        ngl.DashPath2D(path=ngl.Path2D(svg=_ZIGZAG), intervals=(40, 20)),
        ngl.EllipsePath2D(center=(64, 64), radius=(44, 36), start_angle=-90, sweep_angle=sweep),
    ]
    draws = []
    for i, path in enumerate(paths):
        draws.append(ngl.DrawPath2D(path=path, stroke=_stroke(width=2), translate=_tile(i)))
        shape = ngl.DrawPath2D(path=arrow, fill=_color(_RED))
        draws.append(ngl.PathFollow2D(children=[shape], path=path, position=progress, orient=i != 1, translate=_tile(i)))
    return _canvas(cfg, *draws)


@test_render(keyframes=(0.0, 0.5, 1.0))
@ngl.scene(width=W, height=H)
def drawpath2d_morph(cfg: ngl.SceneCfg):
    """Morphed paths: a square into a circle (lines into cubics), a star into a decagon, extrapolated past the
    second path, and paths of different structures shown one after the other"""
    ratio = ngl.AnimatedFloat([ngl.AnimKeyFrameFloat(0, 0), ngl.AnimKeyFrameFloat(1, 1)])
    overshoot = ngl.AnimatedFloat([ngl.AnimKeyFrameFloat(0, 0), ngl.AnimKeyFrameFloat(1, 1.5)])
    square = ngl.Path2D(svg="M64 20 L108 64 L64 108 L20 64 L64 20 Z")
    circle = ngl.Path2D(
        svg="M64 20 C88 20 108 40 108 64 C108 88 88 108 64 108 C40 108 20 88 20 64 C20 40 40 20 64 20 Z"
    )
    star = ngl.PolystarPath2D(center=(64, 64), points=5, outer_radius=50, inner_radius=20)
    decagon = ngl.PolystarPath2D(type="polygon", center=(64, 64), points=10, outer_radius=40)
    small = ngl.Path2D(svg="M44 44 L84 44 L84 84 L44 84 L44 44 Z")
    triangle = ngl.Path2D(svg="M64 24 L104 100 L24 100 Z")
    paths = [
        ngl.PathMorph2D(path0=square, path1=circle, ratio=ratio),
        ngl.PathMorph2D(path0=star, path1=decagon, ratio=ratio),
        ngl.PathMorph2D(path0=small, path1=square, ratio=overshoot),
        ngl.PathMorph2D(path0=triangle, path1=small, ratio=ratio),
    ]
    draws = [
        ngl.DrawPath2D(path=path, fill=_color(_RED), stroke=_stroke(width=3), translate=_tile(i))
        for i, path in enumerate(paths)
    ]
    return _canvas(cfg, *draws)


@test_render()
@ngl.scene(width=W, height=H)
def drawpath2d_squashed(cfg: ngl.SceneCfg):
    """Paths squashed by 10000 to 1 into vertical and horizontal hairlines, the ellipse fading at its ends"""
    vertical = ngl.RectPath2D(rect=(0, 0, 1000, 24))
    horizontal = ngl.RectPath2D(rect=(0, 0, 24, 1000))
    ellipse = ngl.EllipsePath2D(center=(500, 12), radius=(500, 12))
    draws = [
        ngl.DrawPath2D(path=vertical, fill=_color(_WHITE), translate=(32, 8), scale=(0.001, 10), anchor=(0, 0)),
        ngl.DrawPath2D(path=ellipse, fill=_color(_RED), translate=(64, 8), scale=(0.001, 10), anchor=(0, 0)),
        ngl.DrawPath2D(path=horizontal, fill=_color(_BLUE), translate=(8, 224), scale=(10, 0.001), anchor=(0, 0)),
    ]
    return _canvas(cfg, *draws)


@test_render()
@ngl.scene(width=W, height=H)
def drawpath2d_squashed_rotated(cfg: ngl.SceneCfg):
    """Paths squashed by 2500 to 10000 to 1 into rotated hairlines, the ellipse fading at its ends"""
    rect = ngl.RectPath2D(rect=(0, 0, 1000, 24))
    ellipse = ngl.EllipsePath2D(center=(500, 12), radius=(500, 12))
    specs = [
        (rect, _WHITE, (0.0005, 5), 30),
        (ellipse, _RED, (0.0005, 5), -45),
        (rect, _GREEN, (0.001, 5), 60),
        (rect, _BLUE, (0.002, 5), -20),
    ]
    draws = []
    for i, (path, color, scale, rotation) in enumerate(specs):
        tx, ty = _tile(i)
        draws.append(
            ngl.DrawPath2D(
                path=path, fill=_color(color), translate=(tx + 64 - 500, ty + 64 - 12), scale=scale, rotation=rotation
            )
        )
    return _canvas(cfg, *draws)
