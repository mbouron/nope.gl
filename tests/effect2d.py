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

import array
import math
import textwrap

import pynopegl as ngl
from pynopegl_utils.tests.cmp_render import test_render

W, H = 256, 256


def _canvas(cfg: ngl.SceneCfg, *children, duration: float = 1.0):
    cfg.duration = duration
    return ngl.Canvas2D(width=W, height=H, children=list(children))


def _colored_rect(x, y, w, h, color):
    fill = ngl.ColorPaint(color=color)
    return ngl.DrawRect2D(rect=(x, y, w, h), fill=fill)


def _animated_scene():
    r1 = ngl.DrawRect2D(
        rect=(16, 16, 100, 100),
        fill=ngl.ColorPaint(color=(0.8, 0.2, 0.2, 1.0)),
        rotation=ngl.AnimatedFloat(
            [
                ngl.AnimKeyFrameFloat(0.0, 0.0),
                ngl.AnimKeyFrameFloat(3.0, 45.0),
            ]
        ),
    )
    r2 = ngl.DrawRect2D(
        rect=(80, 80, 120, 120),
        fill=ngl.GradientPaint(color0=(0.1, 0.1, 0.9), color1=(0.1, 0.9, 0.1)),
        translate=ngl.AnimatedVec2(
            [
                ngl.AnimKeyFrameVec2(0.0, (0.0, 0.0)),
                ngl.AnimKeyFrameVec2(3.0, (30.0, -20.0)),
            ]
        ),
    )
    r3 = ngl.DrawRect2D(
        rect=(140, 30, 80, 80),
        fill=ngl.ColorPaint(color=(0.2, 0.8, 0.2, 1.0)),
        scale=ngl.AnimatedVec2(
            [
                ngl.AnimKeyFrameVec2(0.0, (1.0, 1.0)),
                ngl.AnimKeyFrameVec2(3.0, (1.5, 0.8)),
            ]
        ),
        corner_radius=(10, 10),
    )
    return [r1, r2, r3]


_SIMPLE_INVERT_SHADER = textwrap.dedent("""
    vec4 main(const ngl_FragmentInput frag) {
        vec4 color = ngl_texture_sample(frag);
        return vec4(1.0 - color.rgb, color.a);
    }
""")


@test_render(keyframes=4, tolerance=3, diff_threshold=0.005)
@ngl.scene(width=W, height=H)
def effect2d_passthrough(cfg: ngl.SceneCfg):
    """Check that an effect without a shader preserves the animated rectangles."""
    effect = ngl.Effect2D(children=_animated_scene())
    return _canvas(cfg, effect, duration=4.0)


@test_render(keyframes=[0, 1, 2, 0])
@ngl.scene(width=W, height=H)
def effect2d_allocation(cfg: ngl.SceneCfg):
    """Check allocation growth and retention, encoded as width in red and height in green.

    Allocate 64x64, grow to 96x96, then grow only the height to 120 while
    narrowing the effect grid. Seeking back must retain 96x120.
    """
    rect = ngl.AnimatedVec4(
        [
            ngl.AnimKeyFrameVec4(0, (16, 16, 57, 57)),
            ngl.AnimKeyFrameVec4(1, (16, 16, 59, 59)),
            ngl.AnimKeyFrameVec4(2, (16, 16, 16, 110)),
        ]
    )
    bounds = ngl.AnimatedVec4(
        [
            ngl.AnimKeyFrameVec4(0, (0, 0, W, H)),
            ngl.AnimKeyFrameVec4(2, (0, 0, 48, 120)),
        ]
    )
    child = ngl.DrawRect2D(rect=rect, fill=ngl.ColorPaint(color=(1, 0, 0, 1)))
    shader = ngl.Effect2DShader(
        glsl=textwrap.dedent("""
            vec4 main(const ngl_FragmentInput frag) {
                return vec4(ngl_texture_dimensions / 255.0, 0.0, 1.0);
            }
        """),
    )
    effect = ngl.Effect2D(children=[child], bounds="rect", rect=bounds, shaders=[shader])
    return _canvas(cfg, effect, duration=3.0)


@test_render(keyframes=[0, 1, 0])
@ngl.scene(width=W, height=H)
def effect2d_fragcoord(cfg: ngl.SceneCfg):
    """Check that seeking back after growing the allocation preserves child fragment coordinates.

    The first and last images must match. Viewport dimensions are multiples
    of 16, making the mirrored ramps identical on both framebuffer orientations.
    """
    rect = ngl.AnimatedVec4(
        [
            ngl.AnimKeyFrameVec4(0, (174, 174, 74, 74)),
            ngl.AnimKeyFrameVec4(1, (126, 126, 122, 122)),
        ]
    )
    paint = ngl.CustomPaint(
        glsl=textwrap.dedent("""
            vec4 main(const ngl_FragmentInput frag) {
                return vec4(abs(fract(gl_FragCoord.xy / 16.0) * 2.0 - 1.0), 0.0, 1.0);
            }
        """),
    )
    child = ngl.DrawRect2D(rect=rect, fill=paint)
    return _canvas(cfg, ngl.Effect2D(children=[child], bounds="canvas"), duration=2.0)


@test_render(keyframes=3)
@ngl.scene(width=W, height=H)
def effect2d_retained_edges(cfg: ngl.SceneCfg):
    """Check edge sampling after shrinking into the bottom-right and top-right corners.

    The first frame fills the canvas and allocates a full-size texture. The
    next frames keep that allocation while rendering a small rectangle.
    Sampling beyond the canvas must extend its edge colors, not read the
    unused part of the texture, on either framebuffer orientation.
    """
    rect = ngl.AnimatedVec4(
        [
            ngl.AnimKeyFrameVec4(0, (0, 0, W, H)),
            ngl.AnimKeyFrameVec4(1, (W - 48, H - 48, 48, 48)),
            ngl.AnimKeyFrameVec4(2, (W - 48, 0, 48, 48)),
        ]
    )
    child = ngl.DrawRect2D(rect=rect, fill=ngl.GradientPaint(color0=(1, 0, 0), color1=(0, 1, 0)))
    shader = ngl.Effect2DShader(
        glsl=textwrap.dedent("""
            vec4 main(const ngl_FragmentInput frag) {
                return ngl_texture_sample(frag, frag.rect_uv * 2.0 - 0.5);
            }
        """),
    )
    effect = ngl.Effect2D(children=[child], bounds="canvas", shaders=[shader])
    return _canvas(cfg, effect, duration=3.0)


_SWAP_HALVES_GLSL = textwrap.dedent("""
    vec4 main(const ngl_FragmentInput frag) {
        return ngl_texture_sample(frag, vec2(fract(frag.rect_uv.x + 0.5), frag.rect_uv.y));
    }
""")


@test_render(tolerance=3)
@ngl.scene(width=W, height=H)
def effect2d_uncropped(cfg: ngl.SceneCfg):
    """Check that disabling cropping lets the shader bring the off-canvas green rectangle into view."""
    red = _colored_rect(0, 0, W, H, (0.8, 0.2, 0.2, 1.0))
    green = _colored_rect(W, 0, W, H, (0.2, 0.8, 0.2, 1.0))
    effect = ngl.Effect2D(
        children=[red, green],
        bounds="rect",
        rect=(0, 0, 2 * W, H),
        crop=False,
        shaders=[ngl.Effect2DShader(glsl=_SWAP_HALVES_GLSL)],
    )
    return _canvas(cfg, effect)


@test_render()
@ngl.scene(width=W, height=H)
def effect2d_uncropped_detail(cfg: ngl.SceneCfg):
    """Check that an uncropped effect preserves one-pixel grid lines in a small viewport.

    Pan a 2048x2048 grid by 1024 pixels into the 256x256 viewport. The image
    should contain white lines every 16 pixels on a black background. A cap
    of twice the viewport would reduce the input to 512x512 and lose the
    lines before the shader samples it.
    """
    paint = ngl.CustomPaint(
        glsl=textwrap.dedent("""
            vec4 main(const ngl_FragmentInput frag) {
                vec2 p = floor(frag.rect_uv * 2048.0);
                vec2 cell = mod(p, 16.0);
                float line = 1.0 - step(1.0, min(cell.x, cell.y));
                return vec4(vec3(line), 1.0);
            }
        """),
    )
    grid = ngl.DrawRect2D(rect=(0, 0, 2048, 2048), fill=paint)
    shader = ngl.Effect2DShader(
        glsl=textwrap.dedent("""
            vec4 main(const ngl_FragmentInput frag) {
                return ngl_texture_sample(frag, frag.rect_uv + vec2(0.5));
            }
        """),
    )
    effect = ngl.Effect2D(
        children=[grid],
        bounds="rect",
        rect=(0, 0, 2048, 2048),
        crop=False,
        shaders=[shader],
    )
    return _canvas(cfg, effect)


@test_render(keyframes=4, tolerance=3, diff_threshold=0.005)
@ngl.scene(width=W, height=H)
def effect2d_opacity(cfg: ngl.SceneCfg):
    """Check that half opacity blends the composited rectangles with the blue background."""
    bg = _colored_rect(0, 0, W, H, (0.1, 0.1, 0.4, 1.0))
    effect = ngl.Effect2D(children=_animated_scene(), opacity=0.5)
    return _canvas(cfg, bg, effect, duration=4.0)


@test_render(keyframes=4, tolerance=3, diff_threshold=0.005)
@ngl.scene(width=W, height=H)
def effect2d_visible_false(cfg: ngl.SceneCfg):
    """Check that only the background remains visible when the effect is hidden."""
    bg = _colored_rect(0, 0, W, H, (0.1, 0.1, 0.4, 1.0))
    effect = ngl.Effect2D(children=_animated_scene(), visible=False)
    return _canvas(cfg, bg, effect, duration=4.0)


@test_render(keyframes=4, tolerance=3, diff_threshold=0.005)
@ngl.scene(width=W, height=H)
def effect2d_grayscale(cfg: ngl.SceneCfg):
    """Check that the grayscale shader converts each animated rectangle to its luminance."""
    effect = ngl.Effect2D(
        children=_animated_scene(),
        shaders=[
            ngl.Effect2DShader(
                glsl=textwrap.dedent("""
                    vec4 main(const ngl_FragmentInput frag) {
                        vec4 color = ngl_texture_sample(frag);
                        float lum = dot(color.rgb, vec3(0.2126, 0.7152, 0.0722));
                        return vec4(lum, lum, lum, color.a);
                    }
                """),
            )
        ],
    )
    return _canvas(cfg, effect, duration=4.0)


@test_render(keyframes=4, tolerance=3, diff_threshold=0.005)
@ngl.scene(width=W, height=H)
def effect2d_invert(cfg: ngl.SceneCfg):
    """Check that the effect inverts the colors of the animated rectangles while preserving alpha."""
    effect = ngl.Effect2D(
        children=_animated_scene(),
        shaders=[ngl.Effect2DShader(glsl=_SIMPLE_INVERT_SHADER)],
    )
    return _canvas(cfg, effect, duration=4.0)


def _get_effect2d_enabled_func():
    enabled = ngl.UniformBool(value=False)
    node_effect = ngl.Effect2D(
        children=[_colored_rect(16, 48, 96, 160, (0.8, 0.2, 0.1, 1.0))],
        shaders=[ngl.Effect2DShader(glsl=_SIMPLE_INVERT_SHADER)],
        enabled=enabled,
    )
    live_effect = ngl.Effect2D(
        children=[_colored_rect(144, 48, 96, 160, (0.8, 0.2, 0.1, 1.0))],
        shaders=[ngl.Effect2DShader(glsl=_SIMPLE_INVERT_SHADER)],
        enabled=False,
    )

    def keyframes_callback(t_id):
        enabled.set_value(t_id % 2 == 1)
        live_effect.set_enabled(t_id % 2 == 0)

    @test_render(
        keyframes=4,
        keyframes_callback=keyframes_callback,
        tolerance=3,
        diff_threshold=0.005,
        exercise_serialization=False,
    )
    @ngl.scene(width=W, height=H)
    def scene_func(cfg: ngl.SceneCfg):
        """Check that live and uniform controls alternate which rectangle has inverted colors."""
        return _canvas(cfg, node_effect, live_effect, duration=4.0)

    return scene_func


effect2d_enabled = _get_effect2d_enabled_func()


_INVERT_SHADER = textwrap.dedent("""\
    vec4 main(const ngl_FragmentInput frag) {
        vec4 color = ngl_texture_sample(frag);
        if (color.a > 0.0)
            color.rgb /= color.a;
        return vec4(1.0 - color.rgb, color.a);
    }
""")

_GRAYSCALE_SHADER = textwrap.dedent("""\
    vec4 main(const ngl_FragmentInput frag) {
        vec4 color = ngl_texture_sample(frag);
        if (color.a > 0.0)
            color.rgb /= color.a;
        float lum = dot(color.rgb, vec3(0.2126, 0.7152, 0.0722));
        return vec4(lum, lum, lum, color.a);
    }
""")


def _get_effect2d_timed_shaders_func():
    invert = ngl.Effect2DShader(
        glsl=_INVERT_SHADER,
        premult=True,
        start=1.0,
        end=2.0,
    )
    grayscale = ngl.Effect2DShader(
        glsl=_GRAYSCALE_SHADER,
        premult=True,
        start=3.0,
        end=4.0,
    )
    effect = ngl.Effect2D(
        children=[_colored_rect(48, 48, 160, 160, (0.8, 0.2, 0.1, 1.0))],
        bounds="canvas",
        shaders=[invert, grayscale],
    )

    def keyframes_callback(t_id):
        if t_id == 2:
            grayscale.set_range(2.0, 3.0)

    @test_render(
        keyframes=4,
        keyframes_callback=keyframes_callback,
        tolerance=3,
        diff_threshold=0.005,
        exercise_serialization=False,
    )
    @ngl.scene(width=W, height=H)
    def scene_func(cfg: ngl.SceneCfg):
        """Check that editing the grayscale range moves the grayscale frame one second earlier."""
        return _canvas(cfg, effect, duration=4.0)

    return scene_func


effect2d_timed_shaders = _get_effect2d_timed_shaders_func()


@test_render(keyframes=1, tolerance=3, diff_threshold=0.005)
@ngl.scene(width=W, height=H)
def effect2d_bounds_rect(cfg: ngl.SceneCfg):
    """Check that explicit bounds clip the inverted rectangle to the specified area."""
    bg = _colored_rect(0, 0, W, H, (0.1, 0.1, 0.4, 1.0))
    effect = ngl.Effect2D(
        children=[_colored_rect(16, 16, 224, 224, (0.8, 0.2, 0.1, 1.0))],
        bounds="rect",
        rect=(64, 32, 96, 160),
        shaders=[ngl.Effect2DShader(glsl=_INVERT_SHADER, premult=True)],
    )
    return _canvas(cfg, bg, effect)


@test_render(keyframes=1, tolerance=3, diff_threshold=0.005)
@ngl.scene(width=W, height=H)
def effect2d_bounds_rect_zero(cfg: ngl.SceneCfg):
    """Check that the default empty rectangle leaves only the background in rect mode."""
    bg = _colored_rect(0, 0, W, H, (0.1, 0.1, 0.4, 1.0))
    effect = ngl.Effect2D(
        children=[_colored_rect(16, 16, 224, 224, (0.8, 0.2, 0.1, 1.0))],
        bounds="rect",
        shaders=[ngl.Effect2DShader(glsl=_INVERT_SHADER, premult=True)],
    )
    return _canvas(cfg, bg, effect)


def _get_effect2d_bounds_live_func():
    uv_shader = textwrap.dedent("""
        vec4 main(const ngl_FragmentInput frag) {
            vec4 color = ngl_texture_sample(frag);
            return vec4(frag.rect_uv, 0.0, 1.0) * color.a;
        }
    """)
    effect = ngl.Effect2D(
        children=[_colored_rect(48, 48, 160, 160, (0.8, 0.2, 0.1, 1.0))],
        rect=(0, 0, 128, H),
        shaders=[ngl.Effect2DShader(glsl=uv_shader)],
    )

    modes = ("children", "canvas", "rect")

    def keyframes_callback(t_id):
        effect.set_bounds(modes[t_id % len(modes)])

    @test_render(
        keyframes=3,
        keyframes_callback=keyframes_callback,
        tolerance=3,
        diff_threshold=0.005,
        exercise_serialization=False,
    )
    @ngl.scene(width=W, height=H)
    def scene_func(cfg: ngl.SceneCfg):
        """Check that the UV gradient follows live changes between child, canvas and rectangle bounds."""
        bg = _colored_rect(0, 0, W, H, (0.1, 0.1, 0.4, 1.0))
        return _canvas(cfg, bg, effect, duration=3.0)

    return scene_func


effect2d_bounds_live = _get_effect2d_bounds_live_func()


def _get_effect2d_enabled_shaders_func():
    enabled = ngl.UniformBool(value=True)
    effect = ngl.Effect2D(
        children=[_colored_rect(48, 48, 160, 160, (0.8, 0.2, 0.1, 1.0))],
        bounds="canvas",
        enabled=enabled,
        shaders=[ngl.Effect2DShader(glsl=_INVERT_SHADER, premult=True)],
    )

    def keyframes_callback(t_id):
        enabled.set_value(t_id % 2 == 0)

    @test_render(
        keyframes=4,
        keyframes_callback=keyframes_callback,
        tolerance=3,
        diff_threshold=0.005,
        exercise_serialization=False,
    )
    @ngl.scene(width=W, height=H)
    def scene_func(cfg: ngl.SceneCfg):
        """Check that disabling the effect bypasses the scheduled inversion shader."""
        return _canvas(cfg, effect, duration=4.0)

    return scene_func


effect2d_enabled_shaders = _get_effect2d_enabled_shaders_func()


@test_render(keyframes=3, tolerance=3, diff_threshold=0.005)
@ngl.scene(width=W, height=H)
def effect2d_shader_passthrough_entry(cfg: ngl.SceneCfg):
    """Check that an empty shader overrides inversion only during its own time range."""
    effect = ngl.Effect2D(
        children=[_colored_rect(48, 48, 160, 160, (0.8, 0.2, 0.1, 1.0))],
        shaders=[
            ngl.Effect2DShader(glsl="", start=1.0, end=2.0),
            ngl.Effect2DShader(glsl=_INVERT_SHADER, premult=True, start=0.0, end=3.0),
        ],
    )
    return _canvas(cfg, effect, duration=3.0)


@test_render(tolerance=3, diff_threshold=0.005)
@ngl.scene(width=W, height=H)
def effect2d_shader_premultiplied_passthrough(cfg: ngl.SceneCfg):
    """Check that an identity shader preserves premultiplied color and matches the adjacent rectangle."""
    color = (0.8, 0.2, 0.1, 0.5)
    baseline = ngl.Effect2D(children=[_colored_rect(16, 48, 96, 160, color)])
    identity = ngl.Effect2D(
        children=[_colored_rect(144, 48, 96, 160, color)],
        shaders=[
            ngl.Effect2DShader(glsl="vec4 main(const ngl_FragmentInput frag) { return ngl_texture_sample(frag); }")
        ],
    )
    bg = _colored_rect(0, 0, W, H, (0.1, 0.1, 0.25, 1.0))
    return _canvas(cfg, bg, baseline, identity)


@test_render()
@ngl.scene(width=W, height=H)
def effect2d_nested_canvas(cfg: ngl.SceneCfg):
    """Check that effects preserve the size and position of nested canvas content.

    All three squares must be 32x32. From left to right: direct rendering,
    an effect containing a canvas with explicit dimensions, and an effect
    containing a canvas with automatic dimensions.
    """
    color = (1, 0, 0, 1)
    children = [_colored_rect(32, 112, 32, 32, color)]
    for x, size in ((112, (W, H)), (192, (0, 0))):
        child = _colored_rect(x, 112, 32, 32, color)
        canvas = ngl.Canvas2D(children=[child], width=size[0], height=size[1])
        children.append(ngl.Effect2D(children=[canvas], bounds="canvas"))
    return _canvas(cfg, *children)


@test_render(keyframes=4, tolerance=3, diff_threshold=0.005)
@ngl.scene(width=W, height=H)
def effect2d_nested_in_group2d(cfg: ngl.SceneCfg):
    """Check that the inverted rectangles rotate together with their parent group."""
    effect = ngl.Effect2D(
        children=_animated_scene(),
        shaders=[ngl.Effect2DShader(glsl=_SIMPLE_INVERT_SHADER)],
    )
    group = ngl.Group2D(children=[effect], rotation=45.0, anchor=(W / 2, H / 2))
    return _canvas(cfg, group, duration=4.0)


@test_render(keyframes=2, tolerance=3, diff_threshold=0.005)
@ngl.scene(width=W, height=H)
def effect2d_nested_transform_bounds(cfg: ngl.SceneCfg):
    """Check that the outer effect tracks the bounds of its translated and scaled child."""
    scale = ngl.AnimatedVec2(
        [
            ngl.AnimKeyFrameVec2(0.0, (1.0, 1.0)),
            ngl.AnimKeyFrameVec2(1.0, (1.75, 1.25)),
        ]
    )
    inner = ngl.Effect2D(
        children=[_colored_rect(24, 72, 48, 80, (0.9, 0.4, 0.1, 1.0))],
        dilation=12.0,
        translate=(128, 0),
        scale=scale,
    )
    outer = ngl.Effect2D(children=[inner])
    bg = _colored_rect(0, 0, W, H, (0.1, 0.1, 0.25, 1.0))
    return _canvas(cfg, bg, outer, duration=2.0)


@test_render(tolerance=3, diff_threshold=0.005)
@ngl.scene(width=W, height=H)
def effect2d_offscreen_canvas_density(cfg: ngl.SceneCfg):
    """Check that the nested effect renders the rotated bar at the offscreen target density."""
    cfg.duration = 1.0

    offscreen_w = offscreen_h = 64
    density_scale = 4
    texture = ngl.Texture2D(
        width=W * density_scale,
        height=H * density_scale,
        min_filter="linear",
        mag_filter="linear",
    )
    bar = ngl.DrawRect2D(
        rect=(-32, 32, 128, 24),
        fill=ngl.ColorPaint(color=(0.95, 0.55, 0.15, 1.0)),
        rotation=30.0,
        anchor=(32, 32),
    )
    effect = ngl.Effect2D(children=[bar])
    offscreen = ngl.OffscreenCanvas2D(
        children=[effect],
        width=offscreen_w,
        height=offscreen_h,
        color_textures=[texture],
        clear_color=(0.1, 0.1, 0.25, 1.0),
    )

    def get_centered_crop_rect(width, height, scale):
        display_w = width * scale
        display_h = height * scale
        return ((width - display_w) / 2, (height - display_h) / 2, display_w, display_h)

    display_rect = get_centered_crop_rect(W, H, density_scale)
    display = ngl.DrawRect2D(rect=display_rect, fill=ngl.TexturePaint(texture=texture))
    return _canvas(cfg, offscreen, display)


@test_render(tolerance=3, diff_threshold=0.005)
@ngl.scene(width=W, height=H)
def effect2d_offscreen_canvas_isolates_transform(cfg: ngl.SceneCfg):
    """Check that the group transform leaves the contents of the offscreen canvas unchanged."""
    cfg.duration = 1.0
    tex = ngl.Texture2D(width=W, height=H)

    effect = ngl.Effect2D(children=[_colored_rect(32, 32, 96, 96, (0.9, 0.4, 0.1, 1.0))])
    offscreen = ngl.OffscreenCanvas2D(
        children=[effect],
        width=0,
        height=0,
        color_textures=[tex],
        clear_color=(0.1, 0.2, 0.15, 1.0),
    )
    display = ngl.DrawRect2D(rect=(0, 0, W, H), fill=ngl.TexturePaint(texture=tex))
    group = ngl.Group2D(children=[offscreen, display], translate=(48, 32), rotation=20.0, anchor=(W / 2, H / 2))
    return _canvas(cfg, group)


def _gaussian_kernel_1d(sigma):
    """Compute a normalized 1D Gaussian kernel."""
    radius = math.ceil(3 * sigma)
    size = 2 * radius + 1
    kernel = []
    for i in range(size):
        x = i - radius
        kernel.append(math.exp(-x * x / (2.0 * sigma * sigma)))
    total = sum(kernel)
    return array.array("f", [w / total for w in kernel]), radius


_GAUSSIAN_BLUR_H_GLSL = textwrap.dedent("""
    vec4 main(const ngl_FragmentInput frag) {
        vec2 texel = 1.0 / frag.rect_size;
        vec4 sum = vec4(0.0);
        for (int x = -radius; x <= radius; x++) {
            float w = kernel.weights[x + radius];
            sum += ngl_texture_sample(frag, frag.rect_uv + vec2(float(x), 0.0) * texel) * w;
        }
        return sum;
    }
""")


_GAUSSIAN_BLUR_V_GLSL = textwrap.dedent("""
    vec4 main(const ngl_FragmentInput frag) {
        vec2 texel = 1.0 / frag.rect_size;
        vec4 sum = vec4(0.0);
        for (int y = -radius; y <= radius; y++) {
            float w = kernel.weights[y + radius];
            sum += ngl_texture_sample(frag, frag.rect_uv + vec2(0.0, float(y)) * texel) * w;
        }
        return sum;
    }
""")


@test_render(tolerance=3, diff_threshold=0.005)
@ngl.scene(width=W, height=H)
def effect2d_resource_scene_texture(cfg: ngl.SceneCfg):
    """Check that the effect samples the gradient rendered into its texture resource."""
    gradient = ngl.DrawGradient(color0=(0.0, 0.0, 1.0), color1=(1.0, 0.0, 0.0), linear=True)
    mask = ngl.Texture2D(
        width=W,
        height=H,
        data_src=gradient,
        min_filter="linear",
        mag_filter="linear",
    )
    effect = ngl.Effect2D(
        children=[_colored_rect(32, 32, 192, 192, (1.0, 1.0, 1.0, 1.0))],
        shaders=[
            ngl.Effect2DShader(
                glsl=textwrap.dedent("""
                    vec4 main(const ngl_FragmentInput frag) {
                        vec4 color = ngl_texture_sample(frag);
                        vec4 tint = mask_sample(frag);
                        return color * tint;
                    }
                """),
                resources={"mask": mask},
            )
        ],
    )
    bg = _colored_rect(0, 0, W, H, (0.1, 0.1, 0.25, 1.0))
    return _canvas(cfg, bg, effect)


@test_render(keyframes=4, tolerance=3, diff_threshold=0.005)
@ngl.scene(width=W, height=H)
def effect2d_blur(cfg: ngl.SceneCfg):
    """Check that horizontal and vertical Gaussian passes blur the animated rectangles in both axes."""
    sigma = 10.0
    weights, radius = _gaussian_kernel_1d(sigma)
    kernel = ngl.Block(
        fields=[ngl.BufferFloat(data=weights, label="weights")],
        label="kernel",
    )
    radius_uniform = ngl.UniformInt(value=radius, label="radius")
    dilation = math.ceil(3 * sigma)
    resources = {"kernel": kernel, "radius": radius_uniform}
    blur_h = ngl.Effect2D(
        children=_animated_scene(),
        shaders=[ngl.Effect2DShader(glsl=_GAUSSIAN_BLUR_H_GLSL, resources=resources)],
        dilation=dilation,
    )
    blur = ngl.Effect2D(
        children=[blur_h],
        shaders=[ngl.Effect2DShader(glsl=_GAUSSIAN_BLUR_V_GLSL, resources=resources)],
        dilation=dilation,
    )
    return _canvas(cfg, blur, duration=4.0)
