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

import textwrap

import pynopegl as ngl
from pynopegl_utils.misc import load_media
from pynopegl_utils.tests.cmp_render import test_render

W, H = 256, 256

_CITY = load_media("city").filename
_CITY_ROTATED90 = load_media("city_rotated90").filename


def _make_texture(path: str = _CITY) -> ngl.Texture2D:
    return ngl.Texture2D(data_src=ngl.Media(filename=path))


def _canvas(cfg: ngl.SceneCfg, *children, duration: float = 1.0):
    cfg.duration = duration
    return ngl.Canvas2D(width=W, height=H, children=list(children))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_color_paint(cfg: ngl.SceneCfg):
    fill = ngl.ColorPaint(color=(0.8, 0.2, 0.2, 1.0))
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_gradient_paint(cfg: ngl.SceneCfg):
    fill = ngl.GradientPaint(
        color0=(0.1, 0.3, 0.9),
        color1=(0.9, 0.5, 0.1),
        pos0=(0.0, 0.0),
        pos1=(1.0, 0.0),
    )
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_gradient_paint_diagonal(cfg: ngl.SceneCfg):
    fill = ngl.GradientPaint(
        color0=(0.05, 0.1, 0.6),
        color1=(0.8, 0.3, 0.05),
        pos0=(0.0, 0.0),
        pos1=(1.0, 1.0),
    )
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_gradient_paint_ellipse(cfg: ngl.SceneCfg):
    """Ellipse filling a wide rect, and a smaller one off-center: the color past the radius is the last one"""
    bg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.1, 0.1, 0.15, 1.0)))
    halo = ngl.GradientPaint(
        color0=(1.0, 0.9, 0.6), color1=(1.0, 0.9, 0.6), opacity1=0.0, pos0=(0.5, 0.5), mode="ellipse"
    )
    spot = ngl.GradientPaint(
        color0=(0.1, 0.6, 0.9), color1=(0.9, 0.2, 0.3), pos0=(0.3, 0.6), radius=(0.25, 0.4), mode="ellipse"
    )
    return _canvas(
        cfg,
        bg,
        ngl.DrawRect2D(rect=(16, 16, W - 32, H / 2 - 24), fill=halo),
        ngl.DrawRect2D(rect=(16, H / 2 + 8, W - 32, H / 2 - 24), fill=spot),
    )


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_gradient4_paint(cfg: ngl.SceneCfg):
    fill = ngl.Gradient4Paint(
        color_tl=(1.0, 0.0, 0.0),
        color_tr=(0.0, 1.0, 0.0),
        color_br=(1.0, 1.0, 0.0),
        color_bl=(0.0, 0.0, 1.0),
    )
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_noise_paint(cfg: ngl.SceneCfg):
    fill = ngl.NoisePaint(type="perlin", octaves=4, seed=42)
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_stroke_inside_corner(cfg: ngl.SceneCfg):
    fill = ngl.ColorPaint(color=(0.15, 0.4, 0.8, 1.0))
    stroke = ngl.Stroke2D(paint=ngl.ColorPaint(color=(1.0, 1.0, 1.0, 1.0)), width=10, alignment="inside")
    return _canvas(cfg, ngl.DrawRect2D(rect=(20, 20, W - 40, H - 40), fill=fill, stroke=stroke, corner_radius=(5, 5)))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_stroke_center_corner(cfg: ngl.SceneCfg):
    fill = ngl.ColorPaint(color=(0.15, 0.4, 0.8, 1.0))
    stroke = ngl.Stroke2D(paint=ngl.ColorPaint(color=(1.0, 1.0, 0.0, 1.0)), width=10, alignment="center")
    return _canvas(cfg, ngl.DrawRect2D(rect=(20, 20, W - 40, H - 40), fill=fill, stroke=stroke, corner_radius=(5, 5)))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_stroke_outside_corner(cfg: ngl.SceneCfg):
    fill = ngl.ColorPaint(color=(0.15, 0.4, 0.8, 1.0))
    stroke = ngl.Stroke2D(paint=ngl.ColorPaint(color=(1.0, 1.0, 1.0, 1.0)), width=10, alignment="outside")
    return _canvas(cfg, ngl.DrawRect2D(rect=(20, 20, W - 40, H - 40), fill=fill, stroke=stroke, corner_radius=(5, 5)))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_stroke_inside(cfg: ngl.SceneCfg):
    fill = ngl.ColorPaint(color=(0.15, 0.4, 0.8, 1.0))
    stroke = ngl.Stroke2D(paint=ngl.ColorPaint(color=(1.0, 1.0, 1.0, 1.0)), width=10, alignment="inside")
    return _canvas(cfg, ngl.DrawRect2D(rect=(20, 20, W - 40, H - 40), fill=fill, stroke=stroke))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_stroke_center(cfg: ngl.SceneCfg):
    fill = ngl.ColorPaint(color=(0.15, 0.4, 0.8, 1.0))
    stroke = ngl.Stroke2D(paint=ngl.ColorPaint(color=(1.0, 1.0, 0.0, 1.0)), width=10, alignment="center")
    return _canvas(cfg, ngl.DrawRect2D(rect=(20, 20, W - 40, H - 40), fill=fill, stroke=stroke))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_stroke_outside(cfg: ngl.SceneCfg):
    fill = ngl.ColorPaint(color=(0.15, 0.4, 0.8, 1.0))
    stroke = ngl.Stroke2D(paint=ngl.ColorPaint(color=(1.0, 1.0, 1.0, 1.0)), width=10, alignment="outside")
    return _canvas(cfg, ngl.DrawRect2D(rect=(20, 20, W - 40, H - 40), fill=fill, stroke=stroke))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_stroke_gradient(cfg: ngl.SceneCfg):
    fill = ngl.ColorPaint(color=(0.08, 0.08, 0.12, 1.0))
    stroke = ngl.Stroke2D(
        paint=ngl.GradientPaint(
            color0=(1.0, 0.0, 0.0),
            color1=(0.0, 0.8, 1.0),
            pos0=(0.0, 0.0),
            pos1=(1.0, 1.0),
        ),
        width=12,
        alignment="inside",
    )
    return _canvas(cfg, ngl.DrawRect2D(rect=(20, 20, W - 40, H - 40), fill=fill, stroke=stroke))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_stroke_gradient4(cfg: ngl.SceneCfg):
    fill = ngl.ColorPaint(color=(0.05, 0.05, 0.08, 1.0))
    stroke = ngl.Stroke2D(
        paint=ngl.Gradient4Paint(
            color_tl=(1.0, 0.0, 0.0),
            color_tr=(0.0, 1.0, 0.0),
            color_br=(1.0, 1.0, 0.0),
            color_bl=(0.0, 0.0, 1.0),
        ),
        width=14,
        alignment="center",
    )
    return _canvas(cfg, ngl.DrawRect2D(rect=(30, 30, W - 60, H - 60), fill=fill, stroke=stroke))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_corner_radius(cfg: ngl.SceneCfg):
    fill = ngl.ColorPaint(color=(0.3, 0.75, 0.3, 1.0))
    return _canvas(cfg, ngl.DrawRect2D(rect=(20, 20, W - 40, H - 40), fill=fill, corner_radius=(30, 30)))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_corner_radius_stroke(cfg: ngl.SceneCfg):
    fill = ngl.ColorPaint(color=(0.2, 0.35, 0.75, 1.0))
    stroke = ngl.Stroke2D(paint=ngl.ColorPaint(color=(1.0, 1.0, 1.0, 1.0)), width=6, alignment="inside")
    return _canvas(
        cfg,
        ngl.DrawRect2D(rect=(20, 20, W - 40, H - 40), fill=fill, stroke=stroke, corner_radius=(24, 24)),
    )


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_blur(cfg: ngl.SceneCfg):
    """Blurred edges: a rect, a rounded rect with its stroke and an ellipse"""
    bg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.1, 0.1, 0.15, 1.0)))
    rect = ngl.DrawRect2D(rect=(24, 24, 88, 64), fill=ngl.ColorPaint(color=(0.9, 0.5, 0.1, 1.0)), blur=8)
    stroke = ngl.Stroke2D(paint=ngl.ColorPaint(color=(1.0, 1.0, 1.0, 1.0)), width=6, alignment="center")
    rounded = ngl.DrawRect2D(
        rect=(144, 24, 88, 88),
        fill=ngl.ColorPaint(color=(0.2, 0.4, 0.9, 1.0)),
        stroke=stroke,
        corner_radius=(24, 24),
        blur=3,
    )
    ellipse = ngl.DrawRect2D(
        rect=(32, 144, 192, 80), fill=ngl.ColorPaint(color=(0.3, 0.75, 0.3, 1.0)), corner_radius=(96, 40), blur=12
    )
    return _canvas(cfg, bg, rect, rounded, ellipse)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_blur_gradient(cfg: ngl.SceneCfg):
    """A shadow: a radial gradient fading out from the center of a scaled rect with blurred edges, the gradient
    continuing over the blur"""
    bg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.95, 0.9, 0.8, 1.0)))
    fill = ngl.RadialGradientPaint(
        radius=(1.0, 2.0),
        stops=[
            ngl.ColorStop(position=0.0, color=(0.0, 0.0, 0.0), opacity=0.6),
            ngl.ColorStop(position=1.0, color=(0.0, 0.0, 0.0), opacity=0.0),
        ],
    )
    shadow = ngl.DrawRect2D(rect=(48, 88, 160, 80), fill=fill, blur=10, scale=(1.25, 1.25))
    return _canvas(cfg, bg, shadow)


@test_render(keyframes=4, tolerance=3, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def drawrect2d_animated_blur(cfg: ngl.SceneCfg):
    """Blur from sharp edges to soft ones"""
    blur = ngl.AnimatedFloat([ngl.AnimKeyFrameFloat(0.0, 0.0), ngl.AnimKeyFrameFloat(3.0, 24.0)])
    fill = ngl.ColorPaint(color=(0.9, 0.5, 0.1, 1.0))
    return _canvas(
        cfg, ngl.DrawRect2D(rect=(64, 64, 128, 128), fill=fill, corner_radius=(16, 16), blur=blur), duration=3.0
    )


def _rect_from_center(
    centerX: float,
    centerY: float,
    sizeX: float,
    sizeY: float,
) -> tuple[float, float, float, float]:
    return (
        centerX - sizeX / 2,
        centerY - sizeY / 2,
        sizeX,
        sizeY,
    )


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_oval(cfg: ngl.SceneCfg):
    """Full ellipse: corner_radius == (rect_w/2, rect_h/2)."""
    rect_w, rect_h = (W - 60) * 0.5, (H - 60)
    rx, ry = rect_w / 2.0, rect_h / 2.0
    return _canvas(
        cfg,
        ngl.DrawRect2D(
            rect=_rect_from_center(W / 2, H / 2, rect_w, rect_h),
            fill=ngl.ColorPaint(color=(0.2, 0.55, 0.85, 1.0)),
            stroke=ngl.Stroke2D(
                paint=ngl.ColorPaint(color=(1.0, 1.0, 1.0, 1.0)),
                width=1.0,
                alignment="inside",
            ),
            corner_radius=(rx, ry),
            rotation=20.0,
        ),
    )


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_opacity(cfg: ngl.SceneCfg):
    bg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.8, 0.1, 0.1, 1.0)))
    fg = ngl.DrawRect2D(
        rect=(40, 40, W - 80, H - 80),
        fill=ngl.ColorPaint(color=(0.1, 0.1, 0.9, 1.0)),
        opacity=0.5,
    )
    return _canvas(cfg, bg, fg)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_clip_rect(cfg: ngl.SceneCfg):
    fill = ngl.GradientPaint(
        color0=(0.9, 0.1, 0.1),
        color1=(0.1, 0.1, 0.9),
        pos0=(0.0, 0.0),
        pos1=(1.0, 0.0),
    )
    return _canvas(
        cfg,
        ngl.DrawRect2D(
            rect=(0, 0, W, H),
            fill=fill,
            clip_rect=(64, 64, 128, 128),
        ),
    )


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_clip_rounded(cfg: ngl.SceneCfg):
    fill = ngl.GradientPaint(
        color0=(0.9, 0.1, 0.1),
        color1=(0.1, 0.1, 0.9),
        pos0=(0.0, 0.0),
        pos1=(1.0, 0.0),
    )
    return _canvas(
        cfg,
        ngl.DrawRect2D(
            rect=(0, 0, W, H),
            fill=fill,
            clip_rect=(64, 64, 128, 128),
            clip_corner_radius=(40, 40),
        ),
    )


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_content_zoom(cfg: ngl.SceneCfg):
    fill = ngl.GradientPaint(
        color0=(0.9, 0.1, 0.1),
        color1=(0.1, 0.9, 0.1),
        pos0=(0.0, 0.0),
        pos1=(1.0, 1.0),
    )
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill, content_zoom=2.5))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_content_translate(cfg: ngl.SceneCfg):
    fill = ngl.GradientPaint(
        color0=(0.1, 0.1, 0.9),
        color1=(0.9, 0.9, 0.1),
        pos0=(0.0, 0.0),
        pos1=(1.0, 0.0),
    )
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill, content_translate=(0.3, 0.0)))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_translate(cfg: ngl.SceneCfg):
    fill = ngl.ColorPaint(color=(0.9, 0.6, 0.1, 1.0))
    return _canvas(cfg, ngl.DrawRect2D(rect=(64, 64, 128, 128), fill=fill, translate=(32.0, 32.0)))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_scale(cfg: ngl.SceneCfg):
    fill = ngl.ColorPaint(color=(0.1, 0.75, 0.4, 1.0))
    return _canvas(cfg, ngl.DrawRect2D(rect=(64, 64, 128, 128), fill=fill, scale=(0.5, 0.5)))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_rotate(cfg: ngl.SceneCfg):
    fill = ngl.ColorPaint(color=(0.75, 0.15, 0.65, 1.0))
    return _canvas(cfg, ngl.DrawRect2D(rect=(64, 64, 128, 128), fill=fill, rotation=45.0))


@test_render(tolerance=1)
@ngl.scene(width=W, height=H)
def drawrect2d_scaled_axes(cfg: ngl.SceneCfg):
    """Rects whose groups scale each axis, drawn as at their size on the screen, anti-aliased a pixel wide on every
    side: a rounded rect and bars from half a pixel to a pixel and a half thick, drawn at a tenth of their size,
    squashed to a tenth of their height, squashed and turned; a narrow pill stretched with an outside stroke"""
    fill = ngl.ColorPaint(color=(0.15, 0.4, 0.8, 1.0))
    white = ngl.ColorPaint(color=(1.0, 1.0, 1.0, 1.0))
    stroke = ngl.Stroke2D(paint=white, width=3, alignment="outside")
    # Rects on the screen around the center of a tile: x, y, width, height, corner radius
    rounded = [(-42, -34, 84, 36, 10)]
    bars = [(-42, 12.25, 84, 0.5, 0), (-42, 20.5, 84, 1, 0), (-42, 28.3, 84, 1.5, 0)]
    tiles = [
        # rects, scale, rotation
        (rounded + bars, (0.1, 0.1), 10),
        (rounded + bars, (1.0, 0.1), 0),
        (rounded + bars, (1.0, 0.1), 25),
        ([(-42, -15, 84, 30, 15)], (2.5, 1.0), 0),
    ]
    draws = []
    for i, (rects, scale, rotation) in enumerate(tiles):
        sx, sy = scale
        children = [
            ngl.DrawRect2D(
                rect=(x / sx, y / sy, w / sx, h / sy),
                corner_radius=(r / sx, r / sy),
                fill=fill if r else white,
                stroke=stroke if i == 3 else None,
            )
            for x, y, w, h, r in rects
        ]
        center = (64 + 128 * (i % 2) + 0.3, 64 + 128 * (i // 2) - 0.4)
        squashed = ngl.Group2D(children=children, scale=scale)
        draws.append(ngl.Group2D(children=[squashed], translate=center, rotation=rotation))
    return _canvas(cfg, *draws)

@test_render(keyframes=4)
@ngl.scene(width=W, height=H)
def drawrect2d_animated_opacity(cfg: ngl.SceneCfg):
    fill = ngl.ColorPaint(color=(0.4, 0.5, 0.9, 1.0))
    opacity_anim = ngl.AnimatedFloat(
        [
            ngl.AnimKeyFrameFloat(0.0, 0.0),
            ngl.AnimKeyFrameFloat(1.0, 0.5),
            ngl.AnimKeyFrameFloat(2.0, 1.0),
            ngl.AnimKeyFrameFloat(3.0, 0.2),
        ]
    )
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill, opacity=opacity_anim), duration=4.0)


@test_render(keyframes=4, tolerance=3, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def drawrect2d_animated_trs(cfg: ngl.SceneCfg):
    fill = ngl.TexturePaint(texture=_make_texture(), scaling="fill")
    stroke = ngl.Stroke2D(
        paint=ngl.ColorPaint(color=(1.0, 1.0, 1.0, 1.0)),
        width=2,
        alignment="inside",
    )
    translate_anim = ngl.AnimatedVec2(
        [
            ngl.AnimKeyFrameVec2(0.0, (0.0, 0.0)),
            ngl.AnimKeyFrameVec2(1.0, (32.0, 16.0)),
            ngl.AnimKeyFrameVec2(2.0, (-16.0, 32.0)),
            ngl.AnimKeyFrameVec2(3.0, (0.0, 0.0)),
        ]
    )
    rotation_anim = ngl.AnimatedFloat(
        [
            ngl.AnimKeyFrameFloat(0.0, 0.0),
            ngl.AnimKeyFrameFloat(1.0, 15.0),
            ngl.AnimKeyFrameFloat(2.0, -10.0),
            ngl.AnimKeyFrameFloat(3.0, 0.0),
        ]
    )
    scale_anim = ngl.AnimatedVec2(
        [
            ngl.AnimKeyFrameVec2(0.0, (1.0, 1.0)),
            ngl.AnimKeyFrameVec2(1.0, (0.8, 1.2)),
            ngl.AnimKeyFrameVec2(2.0, (1.2, 0.8)),
            ngl.AnimKeyFrameVec2(3.0, (1.0, 1.0)),
        ]
    )
    content_zoom_anim = ngl.AnimatedFloat(
        [
            ngl.AnimKeyFrameFloat(0.0, 1.0),
            ngl.AnimKeyFrameFloat(1.0, 1.5),
            ngl.AnimKeyFrameFloat(2.0, 1.2),
            ngl.AnimKeyFrameFloat(3.0, 1.0),
        ]
    )
    content_translate_anim = ngl.AnimatedVec2(
        [
            ngl.AnimKeyFrameVec2(0.0, (0.0, 0.0)),
            ngl.AnimKeyFrameVec2(1.0, (0.15, 0.1)),
            ngl.AnimKeyFrameVec2(2.0, (-0.1, 0.15)),
            ngl.AnimKeyFrameVec2(3.0, (0.0, 0.0)),
        ]
    )
    return _canvas(
        cfg,
        ngl.DrawRect2D(
            rect=(48, 48, W - 96, H - 96),
            fill=fill,
            stroke=stroke,
            corner_radius=(8, 8),
            translate=translate_anim,
            rotation=rotation_anim,
            scale=scale_anim,
            content_zoom=content_zoom_anim,
            content_translate=content_translate_anim,
        ),
        duration=4.0,
    )


@test_render(keyframes=4, tolerance=3, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def drawrect2d_animated_rect(cfg: ngl.SceneCfg):
    """Rect and corner_radius driven by animated nodes."""
    bg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.1, 0.1, 0.15, 1.0)))
    rect_anim = ngl.AnimatedVec4(
        [
            ngl.AnimKeyFrameVec4(0.0, (96, 96, 64, 64)),
            ngl.AnimKeyFrameVec4(1.0, (32, 48, 192, 96)),
            ngl.AnimKeyFrameVec4(2.0, (48, 32, 96, 192)),
            ngl.AnimKeyFrameVec4(3.0, (16, 16, 224, 224)),
        ]
    )
    corner_radius_anim = ngl.AnimatedVec2(
        [
            ngl.AnimKeyFrameVec2(0.0, (0.0, 0.0)),
            ngl.AnimKeyFrameVec2(3.0, (32.0, 32.0)),
        ]
    )
    stroke = ngl.Stroke2D(paint=ngl.ColorPaint(color=(1.0, 1.0, 1.0, 1.0)), width=4, alignment="center")
    fg = ngl.DrawRect2D(
        rect=rect_anim,
        fill=ngl.ColorPaint(color=(0.9, 0.5, 0.1, 1.0)),
        stroke=stroke,
        corner_radius=corner_radius_anim,
    )
    return _canvas(cfg, bg, fg, duration=4.0)


@test_render(keyframes=4, tolerance=3, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def drawrect2d_animated_content(cfg: ngl.SceneCfg):
    fill = ngl.GradientPaint(
        color0=(0.9, 0.1, 0.1),
        color1=(0.1, 0.1, 0.9),
        pos0=(0.0, 0.0),
        pos1=(1.0, 1.0),
    )
    stroke = ngl.Stroke2D(
        paint=ngl.ColorPaint(color=(1.0, 1.0, 1.0, 1.0)),
        width=2,
        alignment="outside",
    )
    content_zoom_anim = ngl.AnimatedFloat(
        [
            ngl.AnimKeyFrameFloat(0.0, 1.0),
            ngl.AnimKeyFrameFloat(1.0, 2.0),
            ngl.AnimKeyFrameFloat(2.0, 1.5),
            ngl.AnimKeyFrameFloat(3.0, 1.0),
        ]
    )
    content_translate_anim = ngl.AnimatedVec2(
        [
            ngl.AnimKeyFrameVec2(0.0, (0.0, 0.0)),
            ngl.AnimKeyFrameVec2(1.0, (0.2, 0.1)),
            ngl.AnimKeyFrameVec2(2.0, (-0.1, 0.2)),
            ngl.AnimKeyFrameVec2(3.0, (0.0, 0.0)),
        ]
    )
    return _canvas(
        cfg,
        ngl.DrawRect2D(
            rect=(0, 0, W, H),
            fill=fill,
            stroke=stroke,
            content_zoom=content_zoom_anim,
            content_translate=content_translate_anim,
        ),
        duration=4.0,
    )


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_group(cfg: ngl.SceneCfg):
    colors = [
        (0.9, 0.1, 0.1, 1.0),
        (0.1, 0.8, 0.1, 1.0),
        (0.1, 0.1, 0.9, 1.0),
        (0.9, 0.8, 0.1, 1.0),
    ]
    rects = []
    for i, color in enumerate(colors):
        x = (i % 2) * (W // 2)
        y = (i // 2) * (H // 2)
        fill = ngl.ColorPaint(color=color)
        rects.append(ngl.DrawRect2D(rect=(x, y, W // 2, H // 2), fill=fill))
    return _canvas(cfg, *rects)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_blending_src_over(cfg: ngl.SceneCfg):
    bg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.2, 0.2, 0.8, 1.0)))
    fg = ngl.DrawRect2D(
        rect=(32, 32, W - 64, H - 64),
        fill=ngl.ColorPaint(color=(0.9, 0.5, 0.1, 0.7)),
    )
    return _canvas(cfg, bg, fg)


@test_render(tolerance=3, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def drawrect2d_texture_paint_none(cfg: ngl.SceneCfg):
    """scaling=none: texture stretched to fill the rect (no aspect-ratio preservation)."""
    fill = ngl.TexturePaint(texture=_make_texture(), scaling="none")
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill))


@test_render(tolerance=3, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def drawrect2d_texture_paint_fit(cfg: ngl.SceneCfg):
    """scaling=fit: texture fits inside rect, pillarboxed (black bars left/right)."""
    fill = ngl.TexturePaint(texture=_make_texture(), scaling="fit")
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill))


@test_render(tolerance=3, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def drawrect2d_texture_paint_fill(cfg: ngl.SceneCfg):
    """scaling=fill: texture fills rect, cropped top/bottom."""
    fill = ngl.TexturePaint(texture=_make_texture(), scaling="fill")
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill))


@test_render(tolerance=3)
@ngl.scene(width=W, height=H)
def drawrect2d_texture_paint_wrap_discard(cfg: ngl.SceneCfg):
    """wrap=discard + content_translate: area outside texture UV [0,1] is discarded."""
    fill = ngl.TexturePaint(texture=_make_texture(), scaling="fit", wrap="discard")
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill, content_translate=(0.2, 0.0)))


@test_render(tolerance=3, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def drawrect2d_texture_paint_fit_translate(cfg: ngl.SceneCfg):
    """scaling=fit + content_translate: pan within the pillarbox bounds (clamped by fit mode)."""
    fill = ngl.TexturePaint(texture=_make_texture(), scaling="fit")
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill, content_translate=(0.2, 0.0)))


@test_render(tolerance=3, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def drawrect2d_texture_paint_fill_zoom(cfg: ngl.SceneCfg):
    """scaling=fill + content_zoom: zoom into the already-cropped texture."""
    fill = ngl.TexturePaint(texture=_make_texture(), scaling="fill")
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill, content_zoom=2.0))


@test_render(tolerance=3, diff_threshold=0.01)
@ngl.scene(width=W, height=H)
def drawrect2d_custom_checkerboard(cfg: ngl.SceneCfg):
    """Checkerboard pattern driven by a tile_count uniform."""
    fill = ngl.CustomPaint(
        glsl=textwrap.dedent("""
            vec4 main(const ngl_FragmentInput frag) {
                // Stabilize exact tile boundaries against interpolation rounding.
                float tx = floor(frag.content_uv.x * tile_count + 1e-4);
                float ty = floor(frag.content_uv.y * tile_count + 1e-4);
                float checker = mod(tx + ty, 2.0);
                return mix(color0, color1, checker);
            }
        """),
        resources={
            "tile_count": ngl.UniformFloat(value=8.0),
            "color0": ngl.UniformVec4(value=(0.9, 0.9, 0.9, 1.0)),
            "color1": ngl.UniformVec4(value=(0.15, 0.15, 0.15, 1.0)),
        },
    )
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_custom_radial_gradient(cfg: ngl.SceneCfg):
    """Radial gradient driven by center, radius, and two color uniforms."""
    fill = ngl.CustomPaint(
        glsl=textwrap.dedent("""
            vec4 main(const ngl_FragmentInput frag) {
                float d = length(frag.content_uv - center) / radius;
                return mix(inner_color, outer_color, clamp(d, 0.0, 1.0));
            }
        """),
        resources={
            "center": ngl.UniformVec2(value=(0.5, 0.5)),
            "radius": ngl.UniformFloat(value=0.6),
            "inner_color": ngl.UniformVec4(value=(1.0, 0.9, 0.2, 1.0)),
            "outer_color": ngl.UniformVec4(value=(0.05, 0.1, 0.5, 1.0)),
        },
    )
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_custom_wave(cfg: ngl.SceneCfg):
    """Horizontal wave stripe pattern driven by frequency, amplitude, and colors."""
    fill = ngl.CustomPaint(
        glsl=textwrap.dedent("""
            vec4 main(const ngl_FragmentInput frag) {
                float wave = sin(frag.content_uv.x * frequency) * amplitude;
                float t = clamp((frag.content_uv.y - 0.5 + wave) * sharpness + 0.5, 0.0, 1.0);
                return mix(color0, color1, t);
            }
        """),
        resources={
            "frequency": ngl.UniformFloat(value=20.0),
            "amplitude": ngl.UniformFloat(value=0.08),
            "sharpness": ngl.UniformFloat(value=20.0),
            "color0": ngl.UniformVec4(value=(0.1, 0.4, 0.9, 1.0)),
            "color1": ngl.UniformVec4(value=(0.9, 0.3, 0.1, 1.0)),
        },
    )
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_custom_vignette(cfg: ngl.SceneCfg):
    """Vignette: uniform base color darkened towards edges by a strength uniform."""
    fill = ngl.CustomPaint(
        glsl=textwrap.dedent("""
            vec4 main(const ngl_FragmentInput frag) {
                vec2 d = frag.content_uv - vec2(0.5);
                float v = 1.0 - clamp(dot(d, d) * strength, 0.0, 1.0);
                return vec4(base_color.rgb * v, base_color.a);
            }
        """),
        resources={
            "base_color": ngl.UniformVec4(value=(0.6, 0.8, 1.0, 1.0)),
            "strength": ngl.UniformFloat(value=6.0),
        },
    )
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill))


@test_render(tolerance=3)
@ngl.scene(width=W, height=H)
def drawrect2d_custom_texture(cfg: ngl.SceneCfg):
    """CustomPaint sampling a texture resource."""
    fill = ngl.CustomPaint(
        glsl="vec4 main(const ngl_FragmentInput frag) { return tex_sample(frag); }",
        resources={
            "tex": ngl.Texture2D(data_src=ngl.Media(filename=_CITY), min_filter="linear", mag_filter="linear"),
        },
    )
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_custom_block(cfg: ngl.SceneCfg):
    """CustomPaint reading colors from a Block (UBO)."""
    block = ngl.Block(
        fields=[
            ngl.UniformVec4(value=(0.9, 0.2, 0.1, 1.0), label="color_a"),
            ngl.UniformVec4(value=(0.1, 0.2, 0.9, 1.0), label="color_b"),
        ],
        layout="std140",
        label="palette",
    )
    fill = ngl.CustomPaint(
        glsl=textwrap.dedent("""
            vec4 main(const ngl_FragmentInput frag) {
                float t = smoothstep(0.0, 1.0, frag.content_uv.x);
                return mix(palette.color_a, palette.color_b, t);
            }
        """),
        resources={"palette": block},
    )
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_custom_fill_and_stroke(cfg: ngl.SceneCfg):
    """Two distinct CustomPaint nodes with their own resources, sharing the same header."""
    header = "#ifndef SHARED_SHADE\n#define SHARED_SHADE\nvec4 shade(vec4 c, float k) { return vec4(c.rgb * k, c.a); }\n#endif\n"
    fill = ngl.CustomPaint(
        glsl=header + "vec4 main(const ngl_FragmentInput frag) { return shade(fill_color, fill_intensity); }",
        resources={
            "fill_color": ngl.UniformVec4(value=(0.9, 0.2, 0.1, 1.0)),
            "fill_intensity": ngl.UniformFloat(value=1.0),
        },
    )
    stroke_paint = ngl.CustomPaint(
        glsl=header + "vec4 main(const ngl_FragmentInput frag) { return shade(stroke_color, stroke_intensity); }",
        resources={
            "stroke_color": ngl.UniformVec4(value=(0.1, 0.3, 0.9, 1.0)),
            "stroke_intensity": ngl.UniformFloat(value=0.5),
        },
    )
    rect = ngl.DrawRect2D(
        rect=(32, 32, W - 64, H - 64),
        fill=fill,
        stroke=ngl.Stroke2D(paint=stroke_paint, width=16.0),
    )
    return _canvas(cfg, rect)


@test_render(tolerance=3)
@ngl.scene(width=W, height=H)
def drawrect2d_custom_shared_fill_and_stroke(cfg: ngl.SceneCfg):
    """One CustomPaint node as both the fill and the stroke, with uniform, texture and block resources."""
    block = ngl.Block(
        fields=[ngl.UniformVec4(value=(0.2, 0.4, 1.0, 1.0), label="tint")],
        layout="std140",
        label="palette",
    )
    paint = ngl.CustomPaint(
        glsl="vec4 main(const ngl_FragmentInput frag) { return mix(tex_sample(frag), palette.tint, amount); }",
        resources={
            "amount": ngl.UniformFloat(value=0.3),
            "tex": ngl.Texture2D(data_src=ngl.Media(filename=_CITY), min_filter="linear", mag_filter="linear"),
            "palette": block,
        },
    )
    rect = ngl.DrawRect2D(
        rect=(32, 32, W - 64, H - 64),
        fill=paint,
        stroke=ngl.Stroke2D(paint=paint, width=16.0),
    )
    return _canvas(cfg, rect)


@test_render(tolerance=3, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def drawrect2d_custom_mrt(cfg: ngl.SceneCfg):
    """CustomPaint with multiple render targets writing to 2 color attachments."""
    fill = ngl.CustomPaint(
        glsl=textwrap.dedent("""
            void main(const ngl_FragmentInput frag) {
                ngl_out_color[0] = vec4(frag.content_uv.x, 0.0, 0.0, 1.0);
                ngl_out_color[1] = vec4(0.0, 0.0, frag.content_uv.y, 1.0);
            }
        """),
        color_output_count=2,
    )
    tex0 = ngl.Texture2D(width=W, height=H)
    tex1 = ngl.Texture2D(width=W, height=H)
    offscreen = ngl.OffscreenCanvas2D(
        children=[ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill)],
        width=0,
        height=0,
        color_textures=[tex0, tex1],
    )
    left = ngl.DrawRect2D(rect=(0, 0, W, H // 2), fill=ngl.TexturePaint(texture=tex0))
    right = ngl.DrawRect2D(rect=(0, H // 2, W, H // 2), fill=ngl.TexturePaint(texture=tex1))
    return _canvas(cfg, offscreen, left, right)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_offscreen_canvas_target_size(cfg: ngl.SceneCfg):
    """Fall back to the target size when there is no parent canvas."""
    cfg.duration = 1.0
    texture = ngl.Texture2D(width=W, height=H)
    offscreen = ngl.OffscreenCanvas2D(
        children=[
            ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.15, 0.15, 0.35, 1.0))),
            ngl.DrawRect2D(rect=(32, 32, W - 64, H - 64), fill=ngl.ColorPaint(color=(0.9, 0.5, 0.1, 1.0))),
        ],
        width=0,
        height=0,
        color_textures=[texture],
    )
    return ngl.Group(children=[offscreen, ngl.DrawTexture(texture=texture)])


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_canvas_multiple_children(cfg: ngl.SceneCfg):
    """Canvas2D with multiple DrawRect2D children drawn in order."""
    r0 = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.2, 0.2, 0.8, 1.0)))
    r1 = ngl.DrawRect2D(rect=(32, 32, W - 64, H - 64), fill=ngl.ColorPaint(color=(0.9, 0.3, 0.1, 1.0)))
    r2 = ngl.DrawRect2D(rect=(64, 64, W - 128, H - 128), fill=ngl.ColorPaint(color=(0.1, 0.9, 0.3, 1.0)))
    return _canvas(cfg, r0, r1, r2)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_canvas_viewport_size(cfg: ngl.SceneCfg):
    """Canvas2D with default (0, 0) dimensions uses viewport size."""
    fill = ngl.ColorPaint(color=(0.7, 0.2, 0.5, 1.0))
    cfg.duration = 1.0
    return ngl.Canvas2D(children=[ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill)])


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_translate(cfg: ngl.SceneCfg):
    """Group2D translation applied to children."""
    fill = ngl.ColorPaint(color=(0.9, 0.6, 0.1, 1.0))
    rect = ngl.DrawRect2D(rect=(0, 0, 128, 128), fill=fill)
    group = ngl.Group2D(children=[rect], translate=(64, 64))
    return _canvas(cfg, group)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_rotate(cfg: ngl.SceneCfg):
    """Group2D rotation applied to children."""
    fill = ngl.ColorPaint(color=(0.75, 0.15, 0.65, 1.0))
    rect = ngl.DrawRect2D(rect=(64, 64, 128, 128), fill=fill)
    group = ngl.Group2D(children=[rect], rotation=45.0, anchor=(128, 128))
    return _canvas(cfg, group)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_scale(cfg: ngl.SceneCfg):
    """Group2D scale applied to children."""
    fill = ngl.ColorPaint(color=(0.1, 0.75, 0.4, 1.0))
    rect = ngl.DrawRect2D(rect=(64, 64, 128, 128), fill=fill)
    group = ngl.Group2D(children=[rect], scale=(0.5, 0.5), anchor=(128, 128))
    return _canvas(cfg, group)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_nested(cfg: ngl.SceneCfg):
    """Nested Group2D: outer translate + inner scale."""
    fill = ngl.ColorPaint(color=(0.3, 0.5, 0.9, 1.0))
    rect = ngl.DrawRect2D(rect=(0, 0, 64, 64), fill=fill)
    inner = ngl.Group2D(children=[rect], scale=(2.0, 2.0))
    outer = ngl.Group2D(children=[inner], translate=(64, 64))
    return _canvas(cfg, outer)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_multiple_children(cfg: ngl.SceneCfg):
    """Group2D with multiple children, translated together."""
    r0 = ngl.DrawRect2D(rect=(0, 0, 64, 64), fill=ngl.ColorPaint(color=(0.9, 0.1, 0.1, 1.0)))
    r1 = ngl.DrawRect2D(rect=(64, 0, 64, 64), fill=ngl.ColorPaint(color=(0.1, 0.9, 0.1, 1.0)))
    group = ngl.Group2D(children=[r0, r1], translate=(64, 96))
    return _canvas(cfg, group)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_opacity(cfg: ngl.SceneCfg):
    """Group2D opacity cascades to children."""
    bg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.8, 0.1, 0.1, 1.0)))
    fg = ngl.DrawRect2D(rect=(32, 32, W - 64, H - 64), fill=ngl.ColorPaint(color=(0.1, 0.1, 0.9, 1.0)))
    group = ngl.Group2D(children=[fg], opacity=0.5)
    return _canvas(cfg, bg, group)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_opacity_nested(cfg: ngl.SceneCfg):
    """Nested Group2D opacity multiplies: 0.5 * 0.5 = 0.25."""
    bg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.8, 0.1, 0.1, 1.0)))
    fg = ngl.DrawRect2D(rect=(32, 32, W - 64, H - 64), fill=ngl.ColorPaint(color=(0.1, 0.1, 0.9, 1.0)))
    inner = ngl.Group2D(children=[fg], opacity=0.5)
    outer = ngl.Group2D(children=[inner], opacity=0.5)
    return _canvas(cfg, bg, outer)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_clip_rect(cfg: ngl.SceneCfg):
    """Group2D clip_rect cascades to children (axis-aligned)."""
    bg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.1, 0.1, 0.15, 1.0)))
    fg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.9, 0.5, 0.1, 1.0)))
    group = ngl.Group2D(children=[fg], clip_rect=(64, 64, 128, 128))
    return _canvas(cfg, bg, group)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_clip_rect_rotate(cfg: ngl.SceneCfg):
    """Group2D clip_rect follows the group rotation (anti-aliased rotated clip edges)."""
    bg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.1, 0.1, 0.15, 1.0)))
    fg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.2, 0.7, 0.9, 1.0)))
    group = ngl.Group2D(children=[fg], clip_rect=(64, 64, 128, 128), rotation=30.0, anchor=(128, 128))
    return _canvas(cfg, bg, group)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_clip_rect_nested(cfg: ngl.SceneCfg):
    """Nested Group2D clip_rects intersect."""
    bg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.1, 0.1, 0.15, 1.0)))
    fg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.9, 0.3, 0.5, 1.0)))
    inner = ngl.Group2D(children=[fg], clip_rect=(96, 32, 128, 192))
    outer = ngl.Group2D(children=[inner], clip_rect=(32, 96, 192, 96))
    return _canvas(cfg, bg, outer)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_clip_rounded(cfg: ngl.SceneCfg):
    """Group2D rounded clip_rect cascades to children (anti-aliased corners)."""
    bg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.1, 0.1, 0.15, 1.0)))
    fg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.9, 0.5, 0.1, 1.0)))
    group = ngl.Group2D(children=[fg], clip_rect=(48, 48, 160, 160), clip_corner_radius=(48, 48))
    return _canvas(cfg, bg, group)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_clip_rounded_rotate(cfg: ngl.SceneCfg):
    """Rounded clip_rect follows the group rotation (rotated rounded corners, AA)."""
    bg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.1, 0.1, 0.15, 1.0)))
    fg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.2, 0.7, 0.9, 1.0)))
    group = ngl.Group2D(
        children=[fg], clip_rect=(64, 64, 128, 128), clip_corner_radius=(40, 40), rotation=30.0, anchor=(128, 128)
    )
    return _canvas(cfg, bg, group)


@test_render(keyframes=4, tolerance=3, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_clip_animated(cfg: ngl.SceneCfg):
    """Group2D clip_rect driven by an AnimatedVec4 (the clip grows over time)."""
    bg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.1, 0.1, 0.15, 1.0)))
    fg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.9, 0.5, 0.1, 1.0)))
    clip_anim = ngl.AnimatedVec4(
        [
            ngl.AnimKeyFrameVec4(0.0, (112, 112, 32, 32)),
            ngl.AnimKeyFrameVec4(3.0, (32, 32, 192, 192)),
        ]
    )
    group = ngl.Group2D(children=[fg], clip_rect=clip_anim)
    return _canvas(cfg, bg, group, duration=3.0)


@test_render(tolerance=3)
@ngl.scene(width=W, height=H)
def drawrect2d_canvas_as_texture(cfg: ngl.SceneCfg):
    """Canvas2D rendered into a Texture2D, then displayed via TexturePaint."""
    offscreen = ngl.Canvas2D(
        width=W,
        height=H,
        children=[
            ngl.DrawRect2D(
                rect=(0, 0, W, H),
                fill=ngl.GradientPaint(
                    color0=(0.9, 0.1, 0.1),
                    color1=(0.1, 0.1, 0.9),
                    pos0=(0.0, 0.0),
                    pos1=(1.0, 0.0),
                ),
            ),
        ],
    )
    tex = ngl.Texture2D(data_src=offscreen)
    fill = ngl.TexturePaint(texture=tex, scaling="none")
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill))


@test_render(keyframes=4, tolerance=3, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def drawrect2d_fill_stroke_opacity(cfg: ngl.SceneCfg):
    content_translate_anim = ngl.AnimatedVec2(
        [
            ngl.AnimKeyFrameVec2(0.0, (0.0, 0.0)),
            ngl.AnimKeyFrameVec2(1.0, (0.3, 0.0)),
            ngl.AnimKeyFrameVec2(2.0, (0.3, 0.3)),
            ngl.AnimKeyFrameVec2(3.0, (0.0, 0.3)),
        ]
    )
    bg_fill = ngl.GradientPaint(
        color0=(0.9, 0.1, 0.1),
        color1=(0.1, 0.9, 0.1),
        pos0=(0.0, 0.0),
        pos1=(1.0, 1.0),
    )
    bg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=bg_fill, content_translate=content_translate_anim)
    fill = ngl.ColorPaint(color=(1.0, 1.0, 1.0, 1.0), opacity=0.25)
    stroke = ngl.Stroke2D(
        paint=ngl.ColorPaint(color=(1.0, 1.0, 1.0, 1.0), opacity=0.5),
        width=20,
        alignment="center",
    )
    fg = ngl.DrawRect2D(rect=(40, 40, W - 80, H - 80), fill=fill, stroke=stroke, corner_radius=(5, 5))
    return _canvas(cfg, bg, fg, duration=4.0)


def _rect_with_margin(rect, margin):
    return (
        rect[0] + margin,
        rect[1] + margin,
        rect[2] - 2 * margin,
        rect[3] - 2 * margin,
    )


@test_render(keyframes=4, tolerance=3, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def drawrect2d_content_orientation_fill(cfg: ngl.SceneCfg):
    """Image with content_orientation=90 animated content_zoom and content_translate in fill scaling mode."""
    margin = 5

    content_zoom_anim = ngl.AnimatedFloat(
        [
            ngl.AnimKeyFrameFloat(0.0, 1.0),
            ngl.AnimKeyFrameFloat(1.0, 2.0),
            ngl.AnimKeyFrameFloat(2.0, 1.5),
            ngl.AnimKeyFrameFloat(3.0, 1.0),
        ]
    )
    content_translate_anim = ngl.AnimatedVec2(
        [
            ngl.AnimKeyFrameVec2(0.0, (0.0, 0.0)),
            ngl.AnimKeyFrameVec2(1.0, (0.2, 0.1)),
            ngl.AnimKeyFrameVec2(2.0, (-0.1, 0.2)),
            ngl.AnimKeyFrameVec2(3.0, (0.0, 0.0)),
        ]
    )

    stroke = ngl.Stroke2D(paint=ngl.ColorPaint(color=(1.0, 1.0, 1.0, 1.0)), width=1, alignment="outside")

    fill_rotated = ngl.TexturePaint(texture=_make_texture(_CITY_ROTATED90), scaling="fill")
    rect_rotated = ngl.DrawRect2D(
        rect=_rect_with_margin((0, 0, W / 2, H), margin),
        fill=fill_rotated,
        stroke=stroke,
        content_orientation=90,
        content_zoom=content_zoom_anim,
        content_translate=content_translate_anim,
    )

    fill = ngl.TexturePaint(texture=_make_texture(_CITY), scaling="fill")
    rect = ngl.DrawRect2D(
        rect=_rect_with_margin((W / 2, 0, W / 2, H), margin),
        fill=fill,
        stroke=stroke,
        content_zoom=content_zoom_anim,
        content_translate=content_translate_anim,
    )

    return _canvas(cfg, ngl.Group2D(children=[rect_rotated, rect]), duration=4.0)


# Fitted image boundaries and scaled edges can fall on sample centers. Allow
# backend rasterization/interpolation ties on those two edge rows or columns.
@test_render(keyframes=4, tolerance=3, diff_threshold=0.005)
@ngl.scene(width=W, height=H)
def drawrect2d_content_orientation_fit(cfg: ngl.SceneCfg):
    """Image with content_orientation=90 with animated scale and content_translate in fit scaling mode."""
    margin = 5

    scale_anim = ngl.AnimatedVec2(
        [
            ngl.AnimKeyFrameVec2(0.0, (1.0, 1.0)),
            ngl.AnimKeyFrameVec2(1.0, (1.0, 2.0)),
            ngl.AnimKeyFrameVec2(2.0, (1.0, 1.5)),
            ngl.AnimKeyFrameVec2(3.0, (1.0, 1.0)),
        ]
    )
    content_translate_anim = ngl.AnimatedVec2(
        [
            ngl.AnimKeyFrameVec2(0.0, (0.0, 0.0)),
            ngl.AnimKeyFrameVec2(1.0, (0.25, 0.1)),
            ngl.AnimKeyFrameVec2(2.0, (-0.25, 0.2)),
            ngl.AnimKeyFrameVec2(3.0, (0.0, 0.0)),
        ]
    )

    stroke = ngl.Stroke2D(paint=ngl.ColorPaint(color=(1.0, 1.0, 1.0, 1.0)), width=1, alignment="outside")

    fill_rotated = ngl.TexturePaint(texture=_make_texture(_CITY_ROTATED90), scaling="fit")
    rect_rotated = ngl.DrawRect2D(
        rect=_rect_with_margin((0, H / 2 - H / 4, W / 2, H / 2), margin),
        fill=fill_rotated,
        stroke=stroke,
        content_orientation=90,
        content_translate=content_translate_anim,
        scale=scale_anim,
    )

    fill = ngl.TexturePaint(texture=_make_texture(_CITY), scaling="fit")
    rect = ngl.DrawRect2D(
        rect=_rect_with_margin((W / 2, H / 2 - H / 4, W / 2, H / 2), margin),
        fill=fill,
        stroke=stroke,
        content_translate=content_translate_anim,
        scale=scale_anim,
    )

    return _canvas(cfg, ngl.Group2D(children=[rect_rotated, rect]), duration=4.0)
