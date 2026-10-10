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
    """Check that a solid fill covers the entire canvas."""
    fill = ngl.ColorPaint(color=(0.8, 0.2, 0.2, 1.0))
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_gradient_paint(cfg: ngl.SceneCfg):
    """Check that the gradient runs from blue on the left to orange on the right."""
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
    """Check that the gradient runs from the top left to the bottom right."""
    fill = ngl.GradientPaint(
        color0=(0.05, 0.1, 0.6),
        color1=(0.8, 0.3, 0.05),
        pos0=(0.0, 0.0),
        pos1=(1.0, 1.0),
    )
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill))


@test_render(tolerance=3, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def drawrect2d_gradient_paint_ellipse(cfg: ngl.SceneCfg):
    """Check that elliptical gradients follow the rect's proportions and clamp at their boundary.

    The top ellipse fades to transparent at the edges of a wide rect. The
    bottom ellipse is off-center with unequal UV radii and keeps color1 outside.
    """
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
    """Check that the fill interpolates between the four corner colors."""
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
    """Check that a fixed seed reproduces the four-octave Perlin noise pattern."""
    fill = ngl.NoisePaint(type="perlin", octaves=4, seed=42)
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_stroke_inside_corner(cfg: ngl.SceneCfg):
    """Check the inner corners when the inside stroke is wider than the corner radius."""
    fill = ngl.ColorPaint(color=(0.15, 0.4, 0.8, 1.0))
    stroke = ngl.Stroke2D(paint=ngl.ColorPaint(color=(1.0, 1.0, 1.0, 1.0)), width=10, alignment="inside")
    return _canvas(cfg, ngl.DrawRect2D(rect=(20, 20, W - 40, H - 40), fill=fill, stroke=stroke, corner_radius=(5, 5)))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_stroke_center_corner(cfg: ngl.SceneCfg):
    """Check the rounded corners when half the centered stroke width equals the corner radius."""
    fill = ngl.ColorPaint(color=(0.15, 0.4, 0.8, 1.0))
    stroke = ngl.Stroke2D(paint=ngl.ColorPaint(color=(1.0, 1.0, 0.0, 1.0)), width=10, alignment="center")
    return _canvas(cfg, ngl.DrawRect2D(rect=(20, 20, W - 40, H - 40), fill=fill, stroke=stroke, corner_radius=(5, 5)))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_stroke_outside_corner(cfg: ngl.SceneCfg):
    """Check that the outside stroke follows the rounded corners without covering the fill."""
    fill = ngl.ColorPaint(color=(0.15, 0.4, 0.8, 1.0))
    stroke = ngl.Stroke2D(paint=ngl.ColorPaint(color=(1.0, 1.0, 1.0, 1.0)), width=10, alignment="outside")
    return _canvas(cfg, ngl.DrawRect2D(rect=(20, 20, W - 40, H - 40), fill=fill, stroke=stroke, corner_radius=(5, 5)))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_stroke_inside(cfg: ngl.SceneCfg):
    """Check that the stroke stays inside the rectangle."""
    fill = ngl.ColorPaint(color=(0.15, 0.4, 0.8, 1.0))
    stroke = ngl.Stroke2D(paint=ngl.ColorPaint(color=(1.0, 1.0, 1.0, 1.0)), width=10, alignment="inside")
    return _canvas(cfg, ngl.DrawRect2D(rect=(20, 20, W - 40, H - 40), fill=fill, stroke=stroke))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_stroke_center(cfg: ngl.SceneCfg):
    """Check that the stroke extends equally inside and outside the rectangle."""
    fill = ngl.ColorPaint(color=(0.15, 0.4, 0.8, 1.0))
    stroke = ngl.Stroke2D(paint=ngl.ColorPaint(color=(1.0, 1.0, 0.0, 1.0)), width=10, alignment="center")
    return _canvas(cfg, ngl.DrawRect2D(rect=(20, 20, W - 40, H - 40), fill=fill, stroke=stroke))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_stroke_outside(cfg: ngl.SceneCfg):
    """Check that the stroke surrounds the rectangle without covering the fill."""
    fill = ngl.ColorPaint(color=(0.15, 0.4, 0.8, 1.0))
    stroke = ngl.Stroke2D(paint=ngl.ColorPaint(color=(1.0, 1.0, 1.0, 1.0)), width=10, alignment="outside")
    return _canvas(cfg, ngl.DrawRect2D(rect=(20, 20, W - 40, H - 40), fill=fill, stroke=stroke))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_stroke_gradient(cfg: ngl.SceneCfg):
    """Check that the inside stroke follows a diagonal gradient around the dark fill."""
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
    """Check that the centered stroke interpolates between the four corner colors."""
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
    """Check that the fill rounds all four corners by the same radius."""
    fill = ngl.ColorPaint(color=(0.3, 0.75, 0.3, 1.0))
    return _canvas(cfg, ngl.DrawRect2D(rect=(20, 20, W - 40, H - 40), fill=fill, corner_radius=(30, 30)))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_corner_radius_stroke(cfg: ngl.SceneCfg):
    """Check that the inside stroke follows the rounded edges of the fill."""
    fill = ngl.ColorPaint(color=(0.2, 0.35, 0.75, 1.0))
    stroke = ngl.Stroke2D(paint=ngl.ColorPaint(color=(1.0, 1.0, 1.0, 1.0)), width=6, alignment="inside")
    return _canvas(
        cfg,
        ngl.DrawRect2D(rect=(20, 20, W - 40, H - 40), fill=fill, stroke=stroke, corner_radius=(24, 24)),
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
    """Check that corner radii equal to half the width and height produce an ellipse."""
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
    """Check that the half-opaque blue rectangle blends with the red background."""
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
    """Check that a rectangular clip reveals only the center of the gradient."""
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
    """Check that the gradient is clipped to a rectangle with rounded corners."""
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
    """Check that zooming magnifies the diagonal gradient within the fixed rectangle."""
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
    """Check that translating the fill shifts the horizontal gradient within the rectangle."""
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
    """Check that translation moves the rectangle down and right by 32 pixels."""
    fill = ngl.ColorPaint(color=(0.9, 0.6, 0.1, 1.0))
    return _canvas(cfg, ngl.DrawRect2D(rect=(64, 64, 128, 128), fill=fill, translate=(32.0, 32.0)))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_scale(cfg: ngl.SceneCfg):
    """Check that scaling halves both dimensions while keeping the rectangle centered."""
    fill = ngl.ColorPaint(color=(0.1, 0.75, 0.4, 1.0))
    return _canvas(cfg, ngl.DrawRect2D(rect=(64, 64, 128, 128), fill=fill, scale=(0.5, 0.5)))


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_rotate(cfg: ngl.SceneCfg):
    """Check that a 45-degree rotation turns the square into a centered diamond."""
    fill = ngl.ColorPaint(color=(0.75, 0.15, 0.65, 1.0))
    return _canvas(cfg, ngl.DrawRect2D(rect=(64, 64, 128, 128), fill=fill, rotation=45.0))


@test_render(keyframes=4)
@ngl.scene(width=W, height=H)
def drawrect2d_animated_opacity(cfg: ngl.SceneCfg):
    """Check that the fill fades in to full opacity and then dims."""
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
    """Check that the stroke follows the animated rectangle while its texture pans and zooms."""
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
    """Check that the outline follows changes to both the rectangle and its corner radii."""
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
    """Check that the gradient pans and zooms within a stationary rectangle."""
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
    """Check that four colored tiles cover the canvas without gaps."""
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
    """Check that source-over blending shows the blue background through the orange fill."""
    bg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.2, 0.2, 0.8, 1.0)))
    fg = ngl.DrawRect2D(
        rect=(32, 32, W - 64, H - 64),
        fill=ngl.ColorPaint(color=(0.9, 0.5, 0.1, 0.7)),
    )
    return _canvas(cfg, bg, fg)


@test_render(tolerance=3, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def drawrect2d_texture_paint_none(cfg: ngl.SceneCfg):
    """Check that disabling aspect ratio correction stretches the image to the whole rectangle."""
    fill = ngl.TexturePaint(texture=_make_texture(), scaling="none")
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill))


@test_render(tolerance=3, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def drawrect2d_texture_paint_fit(cfg: ngl.SceneCfg):
    """Check that fit mode preserves the whole portrait image with black bars on both sides."""
    fill = ngl.TexturePaint(texture=_make_texture(), scaling="fit")
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill))


@test_render(tolerance=3, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def drawrect2d_texture_paint_fill(cfg: ngl.SceneCfg):
    """Check that fill mode crops the top and bottom of the portrait image."""
    fill = ngl.TexturePaint(texture=_make_texture(), scaling="fill")
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill))


@test_render(tolerance=3)
@ngl.scene(width=W, height=H)
def drawrect2d_texture_paint_wrap_discard(cfg: ngl.SceneCfg):
    """Check that discard mode hides samples outside the translated texture."""
    fill = ngl.TexturePaint(texture=_make_texture(), scaling="fit", wrap="discard")
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill, content_translate=(0.2, 0.0)))


@test_render(tolerance=3, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def drawrect2d_texture_paint_fit_translate(cfg: ngl.SceneCfg):
    """Check that panning the fitted image shifts the black bars while preserving the image width."""
    fill = ngl.TexturePaint(texture=_make_texture(), scaling="fit")
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill, content_translate=(0.2, 0.0)))


@test_render(tolerance=3, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def drawrect2d_texture_paint_fill_zoom(cfg: ngl.SceneCfg):
    """Check that zoom magnifies the cropped image in fill mode."""
    fill = ngl.TexturePaint(texture=_make_texture(), scaling="fill")
    return _canvas(cfg, ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill, content_zoom=2.0))


@test_render(tolerance=3, diff_threshold=0.01)
@ngl.scene(width=W, height=H)
def drawrect2d_custom_checkerboard(cfg: ngl.SceneCfg):
    """Check that the tile count uniform produces an eight-by-eight checkerboard."""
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
    """Check that the radial gradient blends from yellow at the center to blue at the given radius."""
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
    """Check that the wave uniforms shape the boundary between the two colors."""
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
    """Check that the vignette darkens the edges while preserving the center color."""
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
    """Check that a custom paint samples the city image from its texture resource."""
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
    """Check that a custom paint blends the two colors from its uniform block."""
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
    """Check that paints sharing a shader header use independent fill and stroke uniforms."""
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
    """Check that the fill and stroke share one paint and its uniform, texture and block resources."""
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
    """Check that separate color attachments produce a red gradient above a blue gradient."""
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
    """Check that a parentless offscreen canvas inherits its texture dimensions."""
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
    """Check that later children cover earlier ones where the rectangles overlap."""
    r0 = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.2, 0.2, 0.8, 1.0)))
    r1 = ngl.DrawRect2D(rect=(32, 32, W - 64, H - 64), fill=ngl.ColorPaint(color=(0.9, 0.3, 0.1, 1.0)))
    r2 = ngl.DrawRect2D(rect=(64, 64, W - 128, H - 128), fill=ngl.ColorPaint(color=(0.1, 0.9, 0.3, 1.0)))
    return _canvas(cfg, r0, r1, r2)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_canvas_viewport_size(cfg: ngl.SceneCfg):
    """Check that a canvas with default dimensions fills the viewport."""
    fill = ngl.ColorPaint(color=(0.7, 0.2, 0.5, 1.0))
    cfg.duration = 1.0
    return ngl.Canvas2D(children=[ngl.DrawRect2D(rect=(0, 0, W, H), fill=fill)])


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_translate(cfg: ngl.SceneCfg):
    """Check that translating the group moves its child to the center of the canvas."""
    fill = ngl.ColorPaint(color=(0.9, 0.6, 0.1, 1.0))
    rect = ngl.DrawRect2D(rect=(0, 0, 128, 128), fill=fill)
    group = ngl.Group2D(children=[rect], translate=(64, 64))
    return _canvas(cfg, group)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_rotate(cfg: ngl.SceneCfg):
    """Check that the child rotates around the group anchor."""
    fill = ngl.ColorPaint(color=(0.75, 0.15, 0.65, 1.0))
    rect = ngl.DrawRect2D(rect=(64, 64, 128, 128), fill=fill)
    group = ngl.Group2D(children=[rect], rotation=45.0, anchor=(128, 128))
    return _canvas(cfg, group)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_scale(cfg: ngl.SceneCfg):
    """Check that the child shrinks toward the group anchor."""
    fill = ngl.ColorPaint(color=(0.1, 0.75, 0.4, 1.0))
    rect = ngl.DrawRect2D(rect=(64, 64, 128, 128), fill=fill)
    group = ngl.Group2D(children=[rect], scale=(0.5, 0.5), anchor=(128, 128))
    return _canvas(cfg, group)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_nested(cfg: ngl.SceneCfg):
    """Check that the inner group scales the child before the outer group translates it."""
    fill = ngl.ColorPaint(color=(0.3, 0.5, 0.9, 1.0))
    rect = ngl.DrawRect2D(rect=(0, 0, 64, 64), fill=fill)
    inner = ngl.Group2D(children=[rect], scale=(2.0, 2.0))
    outer = ngl.Group2D(children=[inner], translate=(64, 64))
    return _canvas(cfg, outer)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_multiple_children(cfg: ngl.SceneCfg):
    """Check that translating the group keeps its two children side by side."""
    r0 = ngl.DrawRect2D(rect=(0, 0, 64, 64), fill=ngl.ColorPaint(color=(0.9, 0.1, 0.1, 1.0)))
    r1 = ngl.DrawRect2D(rect=(64, 0, 64, 64), fill=ngl.ColorPaint(color=(0.1, 0.9, 0.1, 1.0)))
    group = ngl.Group2D(children=[r0, r1], translate=(64, 96))
    return _canvas(cfg, group)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_opacity(cfg: ngl.SceneCfg):
    """Check that the child inherits half opacity from its group."""
    bg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.8, 0.1, 0.1, 1.0)))
    fg = ngl.DrawRect2D(rect=(32, 32, W - 64, H - 64), fill=ngl.ColorPaint(color=(0.1, 0.1, 0.9, 1.0)))
    group = ngl.Group2D(children=[fg], opacity=0.5)
    return _canvas(cfg, bg, group)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_opacity_nested(cfg: ngl.SceneCfg):
    """Check that two nested groups at half opacity give the child quarter opacity."""
    bg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.8, 0.1, 0.1, 1.0)))
    fg = ngl.DrawRect2D(rect=(32, 32, W - 64, H - 64), fill=ngl.ColorPaint(color=(0.1, 0.1, 0.9, 1.0)))
    inner = ngl.Group2D(children=[fg], opacity=0.5)
    outer = ngl.Group2D(children=[inner], opacity=0.5)
    return _canvas(cfg, bg, outer)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_clip_rect(cfg: ngl.SceneCfg):
    """Check that the group clips its child to an axis-aligned rectangle."""
    bg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.1, 0.1, 0.15, 1.0)))
    fg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.9, 0.5, 0.1, 1.0)))
    group = ngl.Group2D(children=[fg], clip_rect=(64, 64, 128, 128))
    return _canvas(cfg, bg, group)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_clip_rect_rotate(cfg: ngl.SceneCfg):
    """Check that the rectangular clip rotates with the group and keeps antialiased edges."""
    bg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.1, 0.1, 0.15, 1.0)))
    fg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.2, 0.7, 0.9, 1.0)))
    group = ngl.Group2D(children=[fg], clip_rect=(64, 64, 128, 128), rotation=30.0, anchor=(128, 128))
    return _canvas(cfg, bg, group)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_clip_rect_nested(cfg: ngl.SceneCfg):
    """Check that the child appears only inside the intersection of both group clips."""
    bg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.1, 0.1, 0.15, 1.0)))
    fg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.9, 0.3, 0.5, 1.0)))
    inner = ngl.Group2D(children=[fg], clip_rect=(96, 32, 128, 192))
    outer = ngl.Group2D(children=[inner], clip_rect=(32, 96, 192, 96))
    return _canvas(cfg, bg, outer)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_clip_rounded(cfg: ngl.SceneCfg):
    """Check that the group clips its child to a rectangle with antialiased rounded corners."""
    bg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.1, 0.1, 0.15, 1.0)))
    fg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.9, 0.5, 0.1, 1.0)))
    group = ngl.Group2D(children=[fg], clip_rect=(48, 48, 160, 160), clip_corner_radius=(48, 48))
    return _canvas(cfg, bg, group)


@test_render()
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_clip_rounded_rotate(cfg: ngl.SceneCfg):
    """Check that the rounded clip rotates with the group and keeps antialiased corners."""
    bg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.1, 0.1, 0.15, 1.0)))
    fg = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.ColorPaint(color=(0.2, 0.7, 0.9, 1.0)))
    group = ngl.Group2D(
        children=[fg], clip_rect=(64, 64, 128, 128), clip_corner_radius=(40, 40), rotation=30.0, anchor=(128, 128)
    )
    return _canvas(cfg, bg, group)


@test_render(keyframes=4, tolerance=3, diff_threshold=0.003)
@ngl.scene(width=W, height=H)
def drawrect2d_group2d_clip_animated(cfg: ngl.SceneCfg):
    """Check that the growing clip reveals more of the child at each keyframe."""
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
    """Check that a texture paint reproduces the gradient drawn on its source canvas."""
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
    """Check that the fill and stroke retain distinct opacities over the moving gradient."""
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
    """Check that correcting a 90-degree rotation matches the original image as it pans and zooms in fill mode."""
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
    """Check that correcting a 90-degree rotation matches the original image as it scales and pans in fit mode."""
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
