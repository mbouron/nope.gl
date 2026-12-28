#
# Copyright 2023-2026 Matthieu Bouron <matthieu.bouron@gmail.com>
# Copyright 2019-2022 GoPro Inc.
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
import atexit
import csv
import hashlib
import itertools
import locale
import math
import os
import pprint
import random
import struct
import tempfile
import weakref
from collections import namedtuple
from pathlib import Path

import pynopegl as ngl
from pynopegl_utils.misc import get_backend, load_media
from pynopegl_utils.toolbox.grid import autogrid_simple

_backend_str = os.environ.get("BACKEND")
_backend = get_backend(_backend_str) if _backend_str else ngl.Backend.AUTO


def _expect_topology_error(call, *args):
    ret = call(*args)
    assert ret < 0, "expected topoligy error"
    return ngl.Error(ret)


def _is_close(a, b, tol=1):
    return abs(a - b) <= tol


def _get_scene():
    return ngl.Scene.from_params(ngl.DrawColor(geometry=ngl.Quad()))


def api_texture_render_once_per_draw():
    """Check render counts for shared textures when successive draws use the same scene time.

    A fixed-size texture renders once per draw. A viewport-sized texture
    renders once for each consumer.
    """

    class Counter(ngl.CustomTexture):
        def __init__(self):
            self.draws = 0
            super().__init__()

        def _draw(self):
            self.draws += 1

    ctx = ngl.Context()
    assert ctx.configure(ngl.Config(offscreen=True, width=16, height=16, backend=_backend)) == 0
    for size, renders in ((16, 1), (0, 2)):
        counter = Counter()
        source = ngl.Group(children=[counter, ngl.DrawColor()])
        texture = ngl.Texture2D(width=size, height=size, data_src=source)
        root = ngl.Group(children=[ngl.DrawTexture(texture), ngl.DrawTexture(texture)])
        assert ctx.set_scene(ngl.Scene.from_params(root)) == 0
        for i in range(2):
            # Repeated scene times still need a new render on each draw.
            assert ctx.draw(0) == 0
            assert counter.draws == (i + 1) * renders
        assert ctx.set_scene(None) == 0


def api_animation_evaluate_edits():
    """Check that standalone animation and velocity evaluation follow edits to keyframes and timestamps."""
    for size, animated_cls, keyframe_cls, velocity_cls in (
        (1, ngl.AnimatedFloat, ngl.AnimKeyFrameFloat, ngl.VelocityFloat),
        (2, ngl.AnimatedVec2, ngl.AnimKeyFrameVec2, ngl.VelocityVec2),
        (3, ngl.AnimatedVec3, ngl.AnimKeyFrameVec3, ngl.VelocityVec3),
        (4, ngl.AnimatedVec4, ngl.AnimKeyFrameVec4, ngl.VelocityVec4),
    ):

        def value(v):
            return v if size == 1 else (v,) * size

        first = keyframe_cls(0, value(0))
        middle = keyframe_cls(1, value(1))
        anim = animated_cls([first, middle])
        velocity = velocity_cls(anim)

        def check_velocity(t, keyframes):
            actual = velocity.evaluate(t)
            fresh = velocity_cls(animated_cls(keyframes))
            assert actual == fresh.evaluate(t)

        assert anim.evaluate(0.5) == value(0.5)
        check_velocity(0.5, [first, middle])

        last = keyframe_cls(2, value(3))
        assert anim.add_keyframes(last) == 0
        check_velocity(1.5, [first, middle, last])
        assert anim.evaluate(1.5) == value(2)
        assert anim.remove_keyframes(middle) == 0
        assert anim.evaluate(1) == value(1.5)
        check_velocity(1, [first, last])
        assert last.set_time(4) == 0
        assert anim.evaluate(1) == value(0.75)
        check_velocity(1, [first, last])


def api_animation_live_timestamps():
    """Check that live timestamp edits preserve the supplied values and invalidate animation consumers.

    Evaluation treats timestamps as non-decreasing without changing the stored
    values. Redraw at the same scene time after each edit to exercise cache
    rebuilding for the animation and its velocity.
    """
    for animated_cls in (ngl.AnimatedFloat, ngl.AnimatedTime):
        keyframes = [ngl.AnimKeyFrameFloat(0, 0), ngl.AnimKeyFrameFloat(1, 0.5), ngl.AnimKeyFrameFloat(2, 1)]
        anim = animated_cls(keyframes)
        children = [anim]
        if animated_cls is ngl.AnimatedFloat:
            children.append(ngl.DrawColor(opacity=ngl.VelocityFloat(anim)))
        scene = ngl.Scene.from_params(ngl.Group(children=children))
        ctx = ngl.Context()
        assert ctx.configure(ngl.Config(offscreen=True, width=16, height=16, backend=_backend)) == 0
        try:
            assert ctx.set_scene(scene) == 0
            assert ctx.draw(1.5) == 0
            assert keyframes[0].set_time(1.25) == 0
            assert [kf.get_time() for kf in keyframes] == [1.25, 1, 2]
            # Exercise cache rebuilding at the same time as the preceding draw.
            assert ctx.draw(1.5) == 0
            assert keyframes[1].set_time(3) == 0
            assert [kf.get_time() for kf in keyframes] == [1.25, 3, 2]
            assert ctx.draw(1.5) == 0
        finally:
            assert ctx.set_scene(None) == 0


def api_animation_keyframes_unordered():
    """Check that unordered keyframes evaluate like keyframes with non-decreasing clamped timestamps."""
    unordered = ngl.AnimatedFloat(
        [ngl.AnimKeyFrameFloat(2, 0), ngl.AnimKeyFrameFloat(1, 1), ngl.AnimKeyFrameFloat(3, 2)]
    )
    clamped = ngl.AnimatedFloat([ngl.AnimKeyFrameFloat(2, 0), ngl.AnimKeyFrameFloat(2, 1), ngl.AnimKeyFrameFloat(3, 2)])
    for t in (0.0, 1.0, 1.5, 2.0, 2.5, 3.0, 4.0):
        assert unordered.evaluate(t) == clamped.evaluate(t), t
    scene = ngl.Scene.from_params(ngl.DrawColor(opacity=unordered))
    ctx = ngl.Context()
    assert ctx.configure(ngl.Config(offscreen=True, width=16, height=16, backend=_backend)) == 0
    assert ctx.set_scene(scene) == 0
    assert ctx.draw(2.5) == 0
    assert ctx.set_scene(None) == 0


def api_animation_keyframes_editing_order():
    """Check that editing either keyframe timestamp first produces the same final interpolation."""
    times = [0.0, 1.0]
    for move_first in (0, 1):
        kfs = [ngl.AnimKeyFrameFloat(5, 0), ngl.AnimKeyFrameFloat(6, 1)]
        opacity = ngl.AnimatedFloat(kfs)
        scene = ngl.Scene.from_params(ngl.DrawColor(opacity=opacity))
        ctx = ngl.Context()
        assert ctx.configure(ngl.Config(offscreen=True, width=16, height=16, backend=_backend)) == 0
        assert ctx.set_scene(scene) == 0
        assert ctx.draw(0.5) == 0
        move_second = 1 - move_first
        assert kfs[move_first].set_time(times[move_first]) == 0
        assert ctx.draw(0.5) == 0
        assert kfs[move_second].set_time(times[move_second]) == 0
        assert ctx.draw(0.5) == 0
        assert [kf.get_time() for kf in kfs] == times, move_first
        assert opacity.evaluate(0.5) == 0.5
        assert ctx.set_scene(None) == 0


def api_animation_keyframes_editing_live(width=16, height=16):
    """Check that live keyframe edits update both evaluated opacity and rendered color."""
    kf0 = ngl.AnimKeyFrameFloat(0, 0)
    kf1 = ngl.AnimKeyFrameFloat(1, 1)
    opacity = ngl.AnimatedFloat([kf0, kf1])
    velocity = ngl.VelocityFloat(opacity)
    draw = ngl.DrawColor(color=(1, 1, 1), opacity=ngl.EvalFloat("o + 0 * v", resources=dict(o=opacity, v=velocity)))
    scene = ngl.Scene.from_params(draw)

    capture_buffer = bytearray(width * height * 4)
    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(
            offscreen=True,
            width=width,
            height=height,
            backend=_backend,
            capture_buffer=capture_buffer,
        )
    )
    assert ret == 0
    assert ctx.set_scene(scene) == 0

    def output_color(t: float):
        assert ctx.draw(t) == 0
        offset = ((height // 2) * width + width // 2) * 4
        return tuple(capture_buffer[offset : offset + 4])

    r, g, b, a = output_color(0.5)
    assert abs(a - 128) <= 1 and r == g == b == a, (r, g, b, a)

    kf_mid = ngl.AnimKeyFrameFloat(0.5, 0, easing="bezier_cubic", easing_args=(0.42, 0.0, 0.58, 1.0))
    assert opacity.insert_keyframes(1, kf_mid) == 0
    assert opacity.evaluate(0.25) == 0
    assert output_color(0.25) == (0, 0, 0, 0)
    assert abs(opacity.evaluate(0.75) - 0.5) < 1e-6
    assert velocity.evaluate(0.25) == 0

    assert opacity.remove_keyframes(kf0) == 0
    assert opacity.remove_keyframes(kf_mid) == 0
    assert output_color(0.0) == (255, 255, 255, 255)
    assert opacity.evaluate(0.0) == 1

    assert opacity.remove_keyframes(kf1) != 0
    assert output_color(0.0) == (255, 255, 255, 255)
    assert ctx.set_scene(None) == 0


def api_animation_keyframes_empty():
    """Check that animations reject removal of the last keyframe and scene creation without keyframes."""
    kf = ngl.AnimKeyFrameFloat(0, 1)
    animation = ngl.AnimatedFloat([kf])
    assert animation.remove_keyframes(kf) != 0
    try:
        ngl.Scene.from_params(ngl.DrawColor(opacity=ngl.AnimatedFloat()))
    except Exception:
        pass
    else:
        assert False


def api_timerange_inverted(width=16, height=16):
    """Check that a time range stays inactive when its start exceeds its end."""
    black = (0, 0, 0, 255)
    red = (255, 0, 0, 255)
    white = (255, 255, 255, 255)

    root = ngl.Group(children=[])
    scene = ngl.Scene.from_params(root, duration=3)

    capture_buffer = bytearray(width * height * 4)
    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(
            offscreen=True,
            width=width,
            height=height,
            backend=_backend,
            capture_buffer=capture_buffer,
        ),
    )
    assert ret == 0
    assert ctx.set_scene(scene) == 0

    def output_color(t: float):
        assert ctx.draw(t) == 0
        offset = ((height // 2) * width + width // 2) * 4
        return tuple(capture_buffer[offset : offset + 4])

    def test_timerange(node: ngl.Node, timerange: ngl.Node, inactive_color: tuple[int, ...]):
        assert root.add_children(node) == 0
        assert output_color(1.5) == inactive_color
        assert timerange.set_start(0.0) == 0
        assert timerange.set_end(2.0) == 0
        assert output_color(0.5) == red
        assert root.remove_children(node) == 0

    trf = ngl.TimeRangeFilter(ngl.DrawColor(color=(1.0, 0.0, 0.0)), start=2.0, end=1.0)
    test_timerange(trf, trf, black)

    rect = ngl.DrawRect2D(rect=(0, 0, width, height), fill=ngl.ColorPaint(color=(1.0, 0.0, 0.0, 1.0)))
    trf2d = ngl.TimeRangeFilter2D(rect, start=2.0, end=1.0)
    canvas = ngl.Canvas2D(width=width, height=height, children=[trf2d])
    test_timerange(canvas, trf2d, black)

    rect = ngl.DrawRect2D(rect=(0, 0, width, height), fill=ngl.ColorPaint(color=(1.0, 1.0, 1.0, 1.0)))
    shader = ngl.Effect2DShader(
        glsl="vec4 main(const ngl_FragmentInput frag) { return vec4(1.0, 0.0, 0.0, 1.0); }", start=2.0, end=1.0
    )
    effect = ngl.Effect2D(children=[rect], shaders=[shader])
    canvas = ngl.Canvas2D(width=width, height=height, children=[effect])
    test_timerange(canvas, shader, white)


def api_timerange_once_reentry(width=16, height=16):
    """Check that reentering a single-render range draws its child again.

    The child may stay prefetched or be released between visits. A nested
    range uses its parent's render time to decide when to draw.
    """
    black = (0, 0, 0, 255)
    red = (255, 0, 0, 255)

    root = ngl.Group(children=[])
    scene = ngl.Scene.from_params(root, duration=4)

    capture_buffer = bytearray(width * height * 4)
    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(
            offscreen=True,
            width=width,
            height=height,
            backend=_backend,
            capture_buffer=capture_buffer,
        ),
    )
    assert ret == 0
    assert ctx.set_scene(scene) == 0

    def output_color(t: float):
        assert ctx.draw(t) == 0
        offset = ((height // 2) * width + width // 2) * 4
        return tuple(capture_buffer[offset : offset + 4])

    def test_once(node: ngl.Node):
        assert root.add_children(node) == 0
        assert output_color(1.2) == red
        assert output_color(1.4) == black
        # Seek before the range and return while the child stays prefetched
        assert output_color(0.5) == black
        assert output_color(1.2) == red
        # Seek past the range and return after the child is released
        assert output_color(2.5) == black
        assert output_color(1.2) == red
        assert root.remove_children(node) == 0

    test_once(
        ngl.TimeRangeFilter(ngl.DrawColor(color=(1.0, 0.0, 0.0)), start=1, end=2, render_time=1.5, prefetch_time=2)
    )

    rect = ngl.DrawRect2D(rect=(0, 0, width, height), fill=ngl.ColorPaint(color=(1.0, 0.0, 0.0, 1.0)))
    trf2d = ngl.TimeRangeFilter2D(rect, start=1, end=2, render_time=1.5, prefetch_time=2)
    test_once(ngl.Canvas2D(width=width, height=height, children=[trf2d]))

    assert ctx.set_loop_range(1, 3) == 0

    def test_nested_once(node: ngl.Node):
        assert root.add_children(node) == 0
        assert output_color(1.2) == red
        assert output_color(1.4) == black
        # The parent skips updates outside [1,2), but keeps the child active.
        for t in (2.5, 0.5, 2.5):
            assert output_color(t) == black
            assert output_color(1.2) == red
            assert output_color(1.4) == black
        assert root.remove_children(node) == 0

    for start, end in ((1, 2), (0, 3)):
        child = ngl.TimeRangeFilter(ngl.DrawColor(color=(1.0, 0.0, 0.0)), start=start, end=end, render_time=1.5)
        test_nested_once(ngl.TimeRangeFilter(child, start=1, end=2))

        rect = ngl.DrawRect2D(rect=(0, 0, width, height), fill=ngl.ColorPaint(color=(1.0, 0.0, 0.0, 1.0)))
        child = ngl.TimeRangeFilter2D(rect, start=start, end=end, render_time=1.5)
        parent = ngl.TimeRangeFilter2D(child, start=1, end=2)
        test_nested_once(ngl.Canvas2D(width=width, height=height, children=[parent]))

    # The child needs its resources when the parent's render_time is inside its
    # range, even if scene time or the playback loop is outside of it.
    for loop_range in ((0, 0), (0, 1)):
        assert ctx.set_loop_range(*loop_range) == 0
        for render_time in (0.5, 1, 2, 3):
            expected = red if 1 <= render_time < 3 else black
            child = ngl.TimeRangeFilter(ngl.DrawColor(color=(1.0, 0.0, 0.0)), start=1, end=3, prefetch_time=0)
            parent = ngl.TimeRangeFilter(child, start=0, end=1, render_time=render_time)

            rect = ngl.DrawRect2D(rect=(0, 0, width, height), fill=ngl.ColorPaint(color=(1.0, 0.0, 0.0, 1.0)))
            child2d = ngl.TimeRangeFilter2D(rect, start=1, end=3, prefetch_time=0)
            parent2d = ngl.TimeRangeFilter2D(child2d, start=0, end=1, render_time=render_time)
            canvas = ngl.Canvas2D(width=width, height=height, children=[parent2d])

            for node in (parent, canvas):
                assert root.add_children(node) == 0
                assert output_color(0.2) == expected
                assert output_color(0.4) == black
                assert output_color(1.2) == black
                assert output_color(0.2) == expected
                assert root.remove_children(node) == 0


def api_backend():
    """Check that context configuration rejects an unknown backend identifier."""
    ctx = ngl.Context()
    fake_backend_cls = namedtuple("FakeBackend", "value")
    fake_backend = fake_backend_cls(value=0x1234)
    ret = ctx.configure(ngl.Config(offscreen=True, width=16, height=16, backend=fake_backend))
    assert ret == ngl.Error.INVALID_ARG
    del ctx


def api_debug():
    """Check that a context can be configured with backend debugging enabled."""
    ctx = ngl.Context()
    ret = ctx.configure(ngl.Config(offscreen=True, width=16, height=16, debug=True, backend=_backend))
    assert ret == 0
    del ctx


def api_reconfigure():
    """Check that drawing succeeds after reconfiguring an existing context."""
    ctx = ngl.Context()
    ret = ctx.configure(ngl.Config(offscreen=True, width=16, height=16, backend=_backend))
    assert ret == 0
    scene = _get_scene()
    assert ctx.set_scene(scene) == 0
    assert ctx.draw(0) == 0
    ret = ctx.configure(ngl.Config(offscreen=True, width=16, height=16, backend=_backend))
    assert ret == 0
    assert ctx.draw(1) == 0
    del ctx


def api_reconfigure_clearcolor(width=16, height=16):
    """Check that reconfiguring the clear color changes the captured pixels."""
    import zlib

    capture_buffer = bytearray(width * height * 4)
    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(offscreen=True, width=width, height=height, backend=_backend, capture_buffer=capture_buffer)
    )
    assert ret == 0
    scene = _get_scene()
    assert ctx.set_scene(scene) == 0
    assert ctx.draw(0) == 0
    assert zlib.crc32(capture_buffer) == 0xB4BD32FA
    ret = ctx.configure(
        ngl.Config(
            offscreen=True,
            width=width,
            height=height,
            backend=_backend,
            capture_buffer=capture_buffer,
            clear_color=(0.4, 0.4, 0.4, 1.0),
        )
    )
    assert ret == 0
    assert ctx.draw(0) == 0
    assert zlib.crc32(capture_buffer) == 0x05C44869
    del capture_buffer
    del ctx


def api_reconfigure_fail():
    """Check that failed reconfiguration disables drawing and context destruction releases the retained scene."""
    ctx = ngl.Context()
    ret = ctx.configure(ngl.Config(offscreen=True, width=16, height=16, backend=_backend))
    assert ret == 0
    root = ngl.Group(children=[ngl.DrawColor(geometry=ngl.Quad())])
    scene = ngl.Scene.from_params(root)
    assert ctx.set_scene(scene) == 0
    assert ctx.draw(0) == 0
    ret = ctx.configure(ngl.Config(offscreen=False, backend=_backend))
    assert ret != 0
    assert ctx.draw(1) != 0
    del ctx
    del scene

    # The failed reconfiguration retained a scene reference for a possible
    # retry. Destroying the unconfigured context must release that reference.
    recovered_scene = ngl.Scene.from_params(root)
    del recovered_scene


def api_resize():
    """Check that an offscreen context accepts a new viewport size."""
    ctx = ngl.Context()
    ret = ctx.configure(ngl.Config(offscreen=True, width=16, height=16, backend=_backend))
    assert ret == 0
    ret = ctx.resize(32, 32)
    assert ret == 0
    del ctx


def api_resize_rejected_with_capture_buffer(width=16, height=16):
    """Check that resizing with a capture buffer is rejected without making the context unusable."""
    capture_buffer = bytearray(width * height * 4)
    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(
            offscreen=True,
            width=width,
            height=height,
            backend=_backend,
            capture_buffer=capture_buffer,
        )
    )
    assert ret == 0
    assert ctx.set_scene(_get_scene()) == 0
    assert ctx.draw(0) == 0

    # The request must be rejected before the backend rebuilds anything, as any
    # other resize failure resets the context
    assert ctx.resize(width * 2, height * 2) != 0
    assert ctx.draw(1) == 0

    assert ctx.set_capture_buffer(None) == 0
    assert ctx.resize(width * 2, height * 2) == 0
    assert ctx.draw(2) == 0
    del ctx


def api_capture_buffer(width=16, height=16):
    """Check that capture buffers can be attached and detached repeatedly without changing captured pixels."""
    import zlib

    ctx = ngl.Context()
    ret = ctx.configure(ngl.Config(offscreen=True, width=width, height=height, backend=_backend))
    assert ret == 0
    scene = _get_scene()
    assert ctx.set_scene(scene) == 0
    for _ in range(2):
        capture_buffer = bytearray(width * height * 4)
        assert ctx.set_capture_buffer(capture_buffer) == 0
        assert ctx.draw(0) == 0
        assert ctx.set_capture_buffer(None) == 0
        assert ctx.draw(0) == 0
        assert zlib.crc32(capture_buffer) == 0xB4BD32FA
    del ctx


def api_ctx_ownership():
    """Check that a scene cannot be attached to two contexts simultaneously."""
    ctx = ngl.Context()
    ctx2 = ngl.Context()
    ret = ctx.configure(ngl.Config(offscreen=True, width=16, height=16, backend=_backend))
    assert ret == 0
    ret = ctx2.configure(ngl.Config(offscreen=True, width=16, height=16, backend=_backend))
    assert ret == 0
    scene = _get_scene()
    assert ctx.set_scene(scene) == 0
    assert ctx.draw(0) == 0
    assert ctx2.set_scene(scene) != 0
    assert ctx2.draw(0) == 0
    del ctx
    del ctx2


def api_ctx_reentry_during_traversal(width=64, height=64):
    """Check that context operations reject callback reentry and the context remains usable afterward."""

    class ReenteringCustomTexture(ngl.CustomTexture):
        def __init__(self):
            self.ctx = None
            self.config = None
            self.capture_buffer = None
            self.results = []
            self.draw_calls = 0
            self.viewport_rejected = False
            super().__init__()

        def _draw(self):
            self.draw_calls += 1
            try:
                self.ctx.get_viewport()
            except Exception:
                self.viewport_rejected = True
            self.results = [
                self.ctx.release_detached_resources(),
                self.ctx.configure(self.config),
                self.ctx.resize(width, height),
                self.ctx.set_capture_buffer(self.capture_buffer),
                self.ctx.set_scene(None),
                self.ctx.update(0),
                self.ctx.draw(0),
            ]

    custom_texture = ReenteringCustomTexture()
    root = ngl.Group(children=[custom_texture, ngl.DrawColor(geometry=ngl.Quad())])
    scene = ngl.Scene.from_params(root, width=width, height=height)

    capture_buffer = bytearray(width * height * 4)
    ctx = ngl.Context()
    custom_texture.ctx = ctx
    config = ngl.Config(
        offscreen=True,
        width=width,
        height=height,
        backend=_backend,
        capture_buffer=capture_buffer,
        debug=True,
    )
    custom_texture.config = config
    custom_texture.capture_buffer = capture_buffer
    ret = ctx.configure(config)
    assert ret == 0
    assert ctx.set_scene(scene) == 0
    assert ctx.draw(0) == 0

    assert custom_texture.draw_calls == 1
    assert custom_texture.viewport_rejected
    assert len(custom_texture.results) == 7
    assert all(ret != 0 for ret in custom_texture.results), custom_texture.results

    # The context came out of the draw intact and still usable
    assert ctx.get_viewport() == (0, 0, width, height)
    assert ctx.release_detached_resources() == 0
    assert ctx.draw(1) == 0

    # Break the cycles the callback needed
    custom_texture.ctx = None
    custom_texture.config = None
    custom_texture.capture_buffer = None

    del ctx
    del scene


def api_range_edits_during_callbacks():
    """Check that atomic range updates are rejected during callbacks and accepted outside them.

    These updates must obey the same guard as individual parameter setters.
    """
    events = []
    trf = ngl.TimeRangeFilter(ngl.DrawColor(), start=0, end=1)
    trf2d = ngl.TimeRangeFilter2D(ngl.Group2D(), start=0, end=1)
    shader = ngl.Effect2DShader(
        glsl="vec4 main(const ngl_FragmentInput frag) { return ngl_texture_sample(frag); }",
        start=0,
        end=1,
    )
    ranges = [trf, trf2d, shader]

    class EditingTexture(ngl.CustomTexture):
        def edit(self):
            events.append([node.set_range(4, 5) for node in ranges])

        def _init(self):
            self.edit()

        def _draw(self):
            self.edit()

        def _uninit(self):
            self.edit()

    custom = EditingTexture()
    canvas = ngl.Canvas2D(children=[trf2d, ngl.Effect2D(shaders=[shader])], width=16, height=16)
    root = ngl.Group(children=[custom, trf, canvas])
    scene = ngl.Scene.from_params(root)
    ctx = ngl.Context()
    assert ctx.configure(ngl.Config(offscreen=True, width=16, height=16, backend=_backend)) == 0
    try:
        assert ctx.set_scene(scene) == 0
        assert ctx.draw(0) == 0
        for node in ranges:
            assert (node.get_start(), node.get_end()) == (0, 1)
            assert node.set_range(10, 15) == 0
            assert (node.get_start(), node.get_end()) == (10, 15)
        assert ctx.draw(11) == 0
        assert ctx.set_scene(None) == 0
        assert events == [[ngl.Error.INVALID_USAGE] * 3] * 4, events
        for node in ranges:
            assert (node.get_start(), node.get_end()) == (10, 15)
            assert node.set_range(0, 1) == 0
    finally:
        assert ctx.set_scene(None) == 0


def api_capture_buffer_rejected_lifetime():
    """Check that rejected buffer replacements retain the active capture buffer until a valid replacement.

    The buffer must stay alive because native code still holds its capture
    pointer.
    """

    class Capture(bytearray):
        pass

    events = []
    ctx = ngl.Context()
    old = Capture(16 * 16 * 4)
    old_ref = weakref.ref(old)
    assert ctx.configure(ngl.Config(offscreen=True, width=16, height=16, backend=_backend, capture_buffer=old)) == 0
    del old

    class EditingTexture(ngl.CustomTexture):
        def edit(self):
            events.append(ctx.set_capture_buffer(None))
            events.append(old_ref() is not None)
            events.append(ctx.configure(ngl.Config(offscreen=True, width=16, height=16, backend=_backend)))
            events.append(old_ref() is not None)

        def _init(self):
            self.edit()

        def _draw(self):
            self.edit()

    custom = EditingTexture()
    scene = ngl.Scene.from_params(ngl.Group(children=[custom, ngl.DrawColor(color=(1, 0, 0))]))
    try:
        assert ctx.set_scene(scene) == 0
        # Check the lifetime before issuing GPU work with the stored pointer.
        assert events == [ngl.Error.INVALID_USAGE, True] * 2, events
        assert ctx.draw(0) == 0
        assert events == [ngl.Error.INVALID_USAGE, True] * 4, events
        assert tuple(old_ref()[:4]) == (255, 0, 0, 255)
        replacement = Capture(16 * 16 * 4)
        replacement_ref = weakref.ref(replacement)
        assert ctx.set_capture_buffer(replacement) == 0
        del replacement
        assert old_ref() is None
        assert replacement_ref() is not None
        assert ctx.set_capture_buffer(None) == 0
        assert replacement_ref() is None
    finally:
        assert ctx.set_capture_buffer(None) == 0
        assert ctx.set_scene(None) == 0


def api_scene_context_transfer():
    """Check that a detached scene can be attached to and drawn by another context."""
    scene = _get_scene()
    ctx = ngl.Context()
    ctx2 = ngl.Context()
    ret = ctx.configure(ngl.Config(offscreen=True, width=16, height=16, backend=_backend))
    assert ret == 0
    ret = ctx2.configure(ngl.Config(offscreen=True, width=16, height=16, backend=_backend))
    assert ret == 0
    assert ctx.set_scene(scene) == 0
    assert ctx.draw(0) == 0
    assert ctx.set_scene(None) == 0
    assert ctx2.set_scene(scene) == 0
    assert ctx2.draw(0) == 0
    assert ctx2.set_scene(None) == 0


def api_scene_lifetime():
    """Check that a context keeps its scene alive after the caller releases its reference."""
    scene = _get_scene()
    ctx = ngl.Context()
    ret = ctx.configure(ngl.Config(offscreen=True, width=16, height=16, backend=_backend))
    assert ret == 0
    assert ctx.set_scene(scene) == 0
    del scene
    assert ctx.draw(0) == 0
    del ctx


def api_scene_mutate():
    """Check that scene ownership allows supported live edits and rejects unsupported graph changes."""
    hook = ngl.Group()
    grid = ngl.GridLayout()
    eval = ngl.EvalVec3()
    draw = ngl.DrawColor(color=eval)
    root = ngl.Group(children=[hook, grid])
    assert hook.add_children(draw) == 0
    scene = ngl.Scene.from_params(root)
    extra = ngl.DrawColor()
    assert hook.add_children(extra) == 0
    assert hook.remove_children(extra) == 0
    _expect_topology_error(grid.add_children, ngl.DrawColor())
    assert draw.set_opacity(0.5) == 0
    assert draw.set_opacity(ngl.UniformFloat()) != 0
    assert eval.update_resources(t=ngl.Time()) != 0
    del scene


def api_scene_incomplete_node():
    """Check that scene validation rejects a node missing required parameters anywhere in the graph."""

    try:
        ngl.Scene.from_params(ngl.Group(children=[ngl.Draw()]))
    except Exception:
        pass
    else:
        assert False, "an incomplete node must be rejected"

    try:
        ngl.Scene.from_params(ngl.Group(children=[ngl.Time(), ngl.Draw()]))
    except Exception:
        pass
    else:
        assert False, "a node without param must not halt the graph validation"


def api_scene_ownership():
    """Check that distinct scenes cannot share the same geometry node."""
    shared_geometry = ngl.Quad()
    scene0 = ngl.Scene.from_params(ngl.DrawColor(geometry=shared_geometry))
    try:
        scene1 = ngl.Scene.from_params(ngl.DrawColor(geometry=shared_geometry))
    except Exception:
        pass
    else:
        del scene1
        assert False
    del scene0


def api_scene_resilience():
    """Check that rejected sharing with a second scene leaves the first scene drawable."""
    shared_geometry = ngl.Quad()
    scene0 = ngl.Scene.from_params(ngl.DrawColor(geometry=shared_geometry))

    ctx = ngl.Context()
    ret = ctx.configure(ngl.Config(offscreen=True, width=16, height=16, backend=_backend))
    assert ret == 0
    assert ctx.set_scene(scene0) == 0
    assert ctx.draw(0) == 0

    try:
        scene1 = ngl.Scene.from_params(ngl.DrawColor(geometry=shared_geometry))
    except Exception:
        pass
    else:
        del scene1
        assert False

    assert ctx.draw(0) == 0
    del scene0
    del ctx


def api_scene_files_during_callbacks():
    """Check that scene file paths stay fixed from the first init callback through the last uninit callback.

    File path updates must be accepted again after the scene is detached.
    """
    with tempfile.TemporaryDirectory(prefix="ngl-scene-files-") as tmp:
        old_path = Path(tmp) / "old.bin"
        new_path = Path(tmp) / "new.bin"
        old_path.write_bytes(array.array("f", [1.0]).tobytes())
        new_path.write_bytes(array.array("f", [2.0]).tobytes())
        buffer = ngl.BufferFloat(filename=str(old_path))
        events = []

        class EditingTexture(ngl.CustomTexture):
            def edit(self, phase):
                try:
                    scene.update_filepath(0, str(new_path))
                except Exception:
                    rejected = True
                else:
                    rejected = False
                events.append((phase, rejected, buffer.get_filename()))

            def _init(self):
                self.edit("init")

            def _draw(self):
                self.edit("draw")

            def _uninit(self):
                self.edit("uninit")

        custom = EditingTexture()
        # The buffer is initialized before its parent and the editing callback.
        scene = ngl.Scene.from_params(ngl.Group(children=[buffer, custom]))
        ctx = ngl.Context()
        assert ctx.configure(ngl.Config(offscreen=True, width=16, height=16, backend=_backend)) == 0
        try:
            assert ctx.set_scene(scene) == 0
            assert ctx.draw(0) == 0
            assert ctx.set_scene(None) == 0
            assert events == [(phase, True, str(old_path)) for phase in ("init", "draw", "uninit")], events
            assert scene.files == [str(old_path)]
            scene.update_filepath(0, str(new_path))
            assert buffer.get_filename() == str(new_path)
            assert scene.files == [str(new_path)]
        finally:
            assert ctx.set_scene(None) == 0


def api_scene_files():
    """Check that the scene file list follows path replacements and live additions or removals of media nodes."""
    # Store abstract file references in the graph
    media = ngl.Media(filename="nope")
    root = ngl.Group(
        children=[
            ngl.Texture2D(data_src=media),
            ngl.Texture2D(data_src=ngl.Media(filename="hamster")),
        ]
    )
    scene = ngl.Scene.from_params(root)

    # Update the ref after the node has been associated with its scene
    media.set_filename("cat")

    assert scene.files == ["cat", "hamster"]

    # Replace the simple filename strings with their corresponding actual file paths
    cat = load_media("cat").filename
    hamster = load_media("hamster").filename
    scene.update_filepath(0, cat)
    scene.update_filepath(1, hamster)
    assert scene.files == [cat, hamster]

    # Associate with the context
    ctx = ngl.Context()
    ret = ctx.configure(ngl.Config(offscreen=True, width=16, height=16, backend=_backend))
    assert ret == 0
    assert ctx.set_scene(scene) == 0
    assert ctx.draw(0) == 0

    # Change one path using live controls
    new_ref = load_media("panda").filename
    media.set_filename(new_ref)
    assert scene.files == [new_ref, hamster]

    # Add/remove one path using live graph edits
    rooster = load_media("rooster").filename
    texture = ngl.Texture2D(data_src=ngl.Media(filename=rooster))
    assert root.add_children(texture) == 0
    assert scene.files == [new_ref, hamster, rooster]
    assert root.remove_children(texture) == 0
    assert scene.files == [new_ref, hamster]

    # Detach the context and check if the change is still persistent like other live controls
    ctx.set_scene(None)
    del ctx
    assert scene.files == [new_ref, hamster]


def api_scene_live_edits(width=64, height=64):
    """Check that detached nodes retain their resources until explicitly released."""
    clock = itertools.count()

    rect1 = ngl.DrawRect2D(rect=(16, 16, 32, 32), fill=ngl.ColorPaint(color=(1.0, 0.0, 0.0, 1.0)))
    group = ngl.Group2D(children=[rect1])
    group2 = ngl.Group2D(children=[])
    rect2 = ngl.DrawRect2D(rect=(0, 0, 8, 8), fill=ngl.ColorPaint(color=(0.0, 1.0, 0.0, 1.0)))
    root = ngl.Canvas2D(children=[group, group2, rect2], width=width, height=height)
    scene = ngl.Scene.from_params(root, width=width, height=height)

    capture_buffer = bytearray(width * height * 4)
    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(offscreen=True, width=width, height=height, backend=_backend, capture_buffer=capture_buffer)
    )
    assert ret == 0
    assert ctx.set_scene(scene) == 0
    assert ctx.draw(next(clock)) == 0

    def output_color():
        o = (height // 2 * width + width // 2) * 4
        return tuple(capture_buffer[o : o + 3])

    initial_color = output_color()
    assert initial_color != (0, 0, 0)
    assert group.holds_resources()
    assert rect2.holds_resources()

    assert root.remove_children(group) == 0
    assert ctx.draw(next(clock)) == 0
    assert output_color() == (0, 0, 0)
    assert root.add_children(group) == 0
    assert ctx.draw(next(clock)) == 0
    assert output_color() == initial_color

    # Insert, move and swap while the scene is paused
    t = next(clock)
    rect3 = ngl.DrawRect2D(rect=(0, 0, width, height), fill=ngl.ColorPaint(color=(0.0, 0.0, 1.0, 1.0)))
    assert root.insert_children(0, rect3) == 0
    assert ctx.draw(t) == 0
    assert output_color() == initial_color
    assert root.move_children(0, 3) == 0
    assert ctx.draw(t) == 0
    assert output_color() == (0, 0, 255)
    assert root.swap_children(2, 3) == 0
    assert ctx.draw(t) == 0
    assert output_color() == initial_color
    assert root.remove_children(rect3) == 0
    assert ctx.draw(t) == 0
    assert output_color() == initial_color

    # Dropping every user reference to a node holding resources must not free it prematurely
    rect4 = ngl.DrawRect2D(rect=(0, 0, 8, 8), fill=ngl.ColorPaint(color=(0.0, 0.0, 1.0, 1.0)))
    assert group.add_children(rect4) == 0
    assert ctx.draw(next(clock)) == 0
    assert group.remove_children(rect4) == 0
    assert ctx.draw(next(clock)) == 0
    assert rect4.holds_resources()
    del rect4

    # Drop scene and add it back
    assert ctx.set_scene(None) == 0
    assert ctx.draw(next(clock)) == 0
    assert output_color() == (0, 0, 0)
    assert ctx.set_scene(scene) == 0
    assert ctx.draw(next(clock)) == 0
    assert output_color() == initial_color

    # Explicitely release resources retained by nodes detached from the scene
    assert root.remove_children(group) == 0
    assert group.holds_resources()
    assert rect1.holds_resources()
    assert ctx.release_detached_resources() == 0
    assert not group.holds_resources()
    assert not rect1.holds_resources()
    assert rect2.holds_resources()
    assert ctx.get_nodes_at_point((width // 2, height // 2)) == []

    assert ctx.draw(next(clock)) == 0
    assert output_color() == (0, 0, 0)
    assert ctx.draw(next(clock)) == 0

    assert root.add_children(group) == 0
    assert ctx.draw(next(clock)) == 0
    assert group.holds_resources()
    assert output_color() == initial_color
    assert ctx.get_nodes_at_point((width // 2, height // 2)) == [rect1.cptr]

    assert group.reparent_child(group, rect1) == 0
    assert group.reparent_child(group2, rect1) == 0
    assert ctx.draw(next(clock)) == 0
    assert group2.reparent_child(group, rect1) == 0
    assert ctx.draw(next(clock)) == 0
    assert group2.reparent_child(group, rect1) != 0
    assert ctx.draw(next(clock)) == 0

    assert ctx.release_detached_resources() == 0
    assert group.holds_resources()
    assert ctx.draw(next(clock)) == 0
    assert output_color() == initial_color

    del ctx
    del scene


def api_capture_buffer_lifetime(width=1024, height=1024):
    """Check that drawing remains valid after the caller releases its capture buffer reference."""
    capture_buffer = bytearray(width * height * 4)
    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(offscreen=True, width=width, height=height, backend=_backend, capture_buffer=capture_buffer)
    )
    assert ret == 0
    del capture_buffer
    scene = _get_scene()
    assert ctx.set_scene(scene) == 0
    assert ctx.draw(0) == 0
    del ctx


# Exercise the HUD rasterization. We can't really check the output, so this is
# just for blind coverage and similar code instrumentalization.
def api_hud(width=234, height=123):
    """Check that repeated draws succeed with the HUD enabled."""
    ctx = ngl.Context()
    ret = ctx.configure(ngl.Config(offscreen=True, width=width, height=height, backend=_backend, hud=True))
    assert ret == 0
    scene = _get_scene()
    assert ctx.set_scene(scene) == 0
    for i in range(60 * 3):
        assert ctx.draw(i / 60.0) == 0
    del ctx


def api_hud_csv(width=16, height=16):
    """Check that HUD CSV output contains the expected timestamps, draw counts and stable resource usage."""
    ctx = ngl.Context()

    # We can't use NamedTemporaryFile because we may not be able to open it
    # twice on some systems
    fd, csvpath = tempfile.mkstemp(suffix=".csv", prefix="ngl-test-hud-")
    os.close(fd)
    atexit.register(lambda: os.remove(csvpath))

    ret = ctx.configure(
        ngl.Config(offscreen=True, width=width, height=height, backend=_backend, hud=True, hud_export_filename=csvpath)
    )
    assert ret == 0
    scene = _get_scene()
    assert ctx.set_scene(scene) == 0
    for t in [0.0, 0.15, 0.30, 0.45, 1.0]:
        # Try to set a locale that messes up the representation of floats
        try:
            locale.setlocale(locale.LC_ALL, "fr_FR.UTF-8")
        except locale.Error:
            print("unable to set french locale")

        assert ctx.draw(t) == 0
    del ctx

    with open(csvpath) as csvfile:
        reader = csv.DictReader(csvfile)
        rows = list(reader)

    time_column = [row["time"] for row in rows]
    assert time_column == ["0.000000", "0.150000", "0.300000", "0.450000", "1.000000"], time_column
    assert all(int(row["Nodes total"]) == 2 for row in rows)
    assert all(int(row["Nodes active"]) == 2 for row in rows)
    assert all(int(row["Render passes"]) == 1 for row in rows)
    assert all(int(row["Draw calls"]) == 1 for row in rows)
    assert all(int(row["Dispatches"]) == 0 for row in rows)
    for column in ("Buffers", "Buffer memory", "Textures", "Texture memory"):
        values = [int(row[column]) for row in rows]
        assert all(value > 0 for value in values), (column, values)
        assert len(set(values)) == 1, (column, values)


def _api_text_live_change(width=320, height=240, font_faces=None):
    import zlib

    ctx = ngl.Context()
    capture_buffer = bytearray(width * height * 4)
    ret = ctx.configure(
        ngl.Config(offscreen=True, width=width, height=height, backend=_backend, capture_buffer=capture_buffer)
    )
    assert ret == 0

    fresh_ctx = ngl.Context()
    fresh_capture = bytearray(width * height * 4)
    assert (
        fresh_ctx.configure(
            ngl.Config(offscreen=True, width=width, height=height, backend=_backend, capture_buffer=fresh_capture)
        )
        == 0
    )

    # An empty string forces the text node to deal with a pipeline with nul
    # attributes, this is what we exercise here, along with a varying up and
    # down number of characters
    text_strings = [
        "Hello",
        "Hello World",
        "World",
        "Hello World!",
        "Greetings",
        "Hello World! Greetings",
        "foo",
        "",
        "foobar",
        "world",
        "hello\nworld",
        "\n\n",
        "last",
    ]

    texts = [ngl.Text(font_faces=font_faces) for _ in range(4)]
    root = autogrid_simple(texts)
    scene = ngl.Scene.from_params(root)
    assert ctx.set_scene(scene) == 0

    assert ctx.draw(0) == 0
    last_crc = zlib.crc32(capture_buffer)
    for i, s in enumerate(text_strings, 1):
        for text in texts:
            text.set_text(s)
        assert ctx.draw(i) == 0
        crc = zlib.crc32(capture_buffer)
        assert crc != last_crc
        last_crc = crc

        # Live edits can grow or reuse the glyph atlas. They must render just
        # like a new scene with the same text and no previously cached glyphs.
        fresh_scene = ngl.Scene.from_string(scene.serialize())
        assert fresh_ctx.set_scene(fresh_scene) == 0
        assert fresh_ctx.draw(i) == 0
        assert capture_buffer == fresh_capture, s

    assert ctx.set_scene(None) == 0
    assert fresh_ctx.set_scene(None) == 0


def api_text_live_change():
    """Check that live text edits, including empty strings, render like freshly constructed scenes."""
    return _api_text_live_change()


def api_text_live_change_with_font():
    """Check that live text edits with an explicit font render like freshly constructed scenes."""
    font_faces = Path(__file__).resolve().parent / "assets" / "fonts" / "Quicksand-Medium.ttf"
    return _api_text_live_change(font_faces=[ngl.FontFace(font_faces.as_posix())])


def api_text_font_loading():
    """Check that invalid font files and face indices are rejected before loading a valid font."""
    font = Path(__file__).resolve().parent / "assets" / "fonts" / "Quicksand-Medium.ttf"
    ctx = ngl.Context()
    assert ctx.configure(ngl.Config(offscreen=True, width=16, height=16, backend=_backend)) == 0

    def set_font(path, index=0):
        text = ngl.Text("Hello", font_faces=[ngl.FontFace(str(path), index=index)])
        return ctx.set_scene(ngl.Scene.from_params(text))

    with tempfile.TemporaryDirectory() as tmp:
        invalid = Path(tmp) / "invalid.ttf"
        assert set_font(invalid) < 0  # missing file
        for data in (b"", b"not a font", font.read_bytes()[:12]):
            invalid.write_bytes(data)
            assert set_font(invalid) < 0
        assert set_font(font, index=1) < 0  # a single-face font has no face 1
        assert set_font(font) == 0
        assert ctx.draw(0) == 0
        assert ctx.set_scene(None) == 0


def api_text_font_scale():
    """Check that equivalent point-size and DPI pairs preserve multiline layout and glyph geometry."""
    font = Path(__file__).resolve().parent / "assets" / "fonts" / "Quicksand-Medium.ttf"
    width, height = 320, 240
    capture = bytearray(width * height * 4)
    ctx = ngl.Context()
    assert (
        ctx.configure(ngl.Config(offscreen=True, width=width, height=height, backend=_backend, capture_buffer=capture))
        == 0
    )
    for sizes in (((27, 96), (36, 72), (18, 144)), ((19, 96), (38, 48), (8, 228))):
        images = []
        for pt_size, dpi in sizes:
            text = ngl.Text(
                "Bézier\nHello world!",
                font_faces=[ngl.FontFace(str(font))],
                pt_size=pt_size,
                dpi=dpi,
                scale_mode="fixed",
            )
            assert ctx.set_scene(ngl.Scene.from_params(text)) == 0
            assert ctx.draw(0) == 0
            images.append(bytes(capture))
        assert any(images[0][::4])  # actually drew glyphs
        assert images[0] == images[1] == images[2]
    assert ctx.set_scene(None) == 0


def api_text_font_units():
    """Check that fitted text and its effects preserve their appearance across requested pixel sizes."""
    font_dir = Path(__file__).resolve().parent / "assets" / "fonts"
    fonts = [font_dir / name for name in ("Quicksand-Medium.ttf", "Cairo-SemiBold.ttf")]
    capture = bytearray(320 * 240 * 4)
    ctx = ngl.Context()
    assert (
        ctx.configure(ngl.Config(offscreen=True, width=320, height=240, backend=_backend, capture_buffer=capture)) == 0
    )
    for effect in (None, {"outline": 0.05}, {"blur": 0.05}, {"glow": 0.2}):
        images = []
        # Include outlines smaller than a pixel and a fractional pixel size.
        for pt_size, dpi in ((1, 1), (12, 96), (37, 97), (144, 144)):
            text = ngl.Text(
                "AV ffi Bézier رَسْميّ",
                font_faces=[ngl.FontFace(str(font)) for font in fonts],
                pt_size=pt_size,
                dpi=dpi,
                padding=0,
                font_scale=0.6,
                effects=[ngl.TextEffect(**effect)] if effect else [],
            )
            assert ctx.set_scene(ngl.Scene.from_params(text)) == 0
            assert ctx.draw(0) == 0
            images.append(bytes(capture))
        assert any(images[0][::4])
        for image in images[1:]:
            assert max(abs(a - b) for a, b in zip(images[0], image)) <= 1
    assert ctx.set_scene(None) == 0


def api_text_font_fallback_units():
    """Check that fallback glyphs and effects match the fallback font used on its own.

    Give the primary and fallback fonts different units per em to ensure that
    geometry and effects use the selected fallback face's units.
    """
    font_dir = Path(__file__).resolve().parent / "assets" / "fonts"
    primary = bytearray((font_dir / "Quicksand-Medium.ttf").read_bytes())
    # Give the primary font a different upem from the Arabic fallback (1000).
    nb_tables = struct.unpack_from(">H", primary, 4)[0]
    for i in range(nb_tables):
        tag, _, offset, _ = struct.unpack_from(">4sIII", primary, 12 + i * 16)
        if tag == b"head":
            struct.pack_into(">H", primary, offset + 18, 2000)
            struct.pack_into(">I", primary, offset + 8, 0)  # unused checksum adjustment
            break
    else:
        assert False, "missing head table"

    capture = bytearray(320 * 240 * 4)
    ctx = ngl.Context()
    assert (
        ctx.configure(ngl.Config(offscreen=True, width=320, height=240, backend=_backend, capture_buffer=capture)) == 0
    )
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "primary.ttf"
        path.write_bytes(primary)
        fallback = font_dir / "Cairo-SemiBold.ttf"
        for effect in (None, {"outline": 0.05}, {"blur": 0.05}, {"glow": 0.2}):
            images = []
            for fonts in ([fallback], [path, fallback]):
                text = ngl.Text(
                    "رَسْميّ",
                    font_faces=[ngl.FontFace(str(font)) for font in fonts],
                    pt_size=37,
                    dpi=97,
                    scale_mode="fixed",
                    effects=[ngl.TextEffect(**effect)] if effect else [],
                )
                assert ctx.set_scene(ngl.Scene.from_params(text)) == 0
                assert ctx.draw(0) == 0
                images.append(bytes(capture))
            assert any(images[0][::4])
            assert images[0] == images[1]
        assert ctx.set_scene(None) == 0


def api_text_font_collection():
    """Check that each selected face in a font collection matches its standalone font."""
    font_dir = Path(__file__).resolve().parent / "assets" / "fonts"
    fonts = [font_dir / "Quicksand-Medium.ttf", font_dir / "Cairo-SemiBold.ttf"]

    # Wrap the existing SFNT fonts in a TTC, relocating their table offsets.
    collection = bytearray(struct.pack(">4s4I", b"ttcf", 0x10000, 2, 0, 0))
    for i, font in enumerate(fonts):
        collection.extend(b"\0" * (-len(collection) % 4))
        offset = len(collection)
        struct.pack_into(">I", collection, 12 + 4 * i, offset)
        data = bytearray(font.read_bytes())
        nb_tables = struct.unpack_from(">H", data, 4)[0]
        for table in range(nb_tables):
            pos = 12 + table * 16 + 8
            table_offset = struct.unpack_from(">I", data, pos)[0]
            struct.pack_into(">I", data, pos, table_offset + offset)
            if data[pos - 8 : pos - 4] == b"head":
                struct.pack_into(">I", data, table_offset + 8, 0)  # unused checksum adjustment in a TTC
        collection.extend(data)

    capture = bytearray(320 * 240 * 4)
    ctx = ngl.Context()
    assert (
        ctx.configure(ngl.Config(offscreen=True, width=320, height=240, backend=_backend, capture_buffer=capture)) == 0
    )

    def render(path, index):
        text = ngl.Text("Hello\nBézier", font_faces=[ngl.FontFace(str(path), index=index)])
        assert ctx.set_scene(ngl.Scene.from_params(text)) == 0
        assert ctx.draw(0) == 0
        return bytes(capture)

    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "fonts.ttc"
        path.write_bytes(collection)
        images = [render(font, 0) for font in fonts]
        assert images[0] != images[1]
        for i, image in enumerate(images):
            assert render(path, i) == image
        assert ctx.set_scene(None) == 0


def api_media_sharing_failure():
    """Check scene creation with a media node shared by multiple textures."""
    ctx = ngl.Context()
    ret = ctx.configure(ngl.Config(offscreen=True, width=16, height=16, backend=_backend))
    assert ret == 0
    m = ngl.Media("/dev/null")
    root = ngl.Group(children=[ngl.Texture2D(data_src=m), ngl.Texture2D(data_src=m)])
    try:
        ngl.Scene.from_params(root)
        assert False, "scene init should have failed"
    except Exception:
        pass


def api_media_nonblocking(width=64, height=64, timeout=30):
    """Check that non-blocking media replacements preserve the displayed image until decoding completes.

    Replace some images again before they are displayed. Redraw at the same
    scene time until needs_redraw() clears, then compare the results with a
    blocking context.
    """
    import time

    replacements = [["panda"], ["city"], ["rooster", "fallen_leaf"], ["hamster", "city_rotated90", "rooster"]]
    captures = []
    for nonblocking in (False, True):
        capture_buffer = bytearray(width * height * 4)
        ctx = ngl.Context()
        config = ngl.Config(
            offscreen=True,
            width=width,
            height=height,
            backend=_backend,
            capture_buffer=capture_buffer,
            media_nonblocking=nonblocking,
        )
        assert ctx.configure(config) == 0
        media = ngl.Media(load_media("rooster").filename)
        scene = ngl.Scene.from_params(ngl.DrawTexture(ngl.Texture2D(data_src=media)))
        assert ctx.set_scene(scene) == 0
        assert ctx.draw(0) == 0
        assert ctx.needs_redraw() == 0
        displayed = bytes(capture_buffer)

        frames = []
        for names in replacements:
            for name in names:
                assert media.set_filename(load_media(name).filename) == 0
                assert ctx.draw(0) == 0
                if ctx.needs_redraw():
                    assert bytes(capture_buffer) == displayed, f"{name}: the previous image is not displayed"
                else:
                    displayed = bytes(capture_buffer)
            start = time.monotonic()
            while ctx.needs_redraw():
                assert nonblocking
                assert time.monotonic() - start < timeout, f"{names[-1]}: drawing not complete after {timeout}s"
                time.sleep(0.001)
                assert ctx.draw(0) == 0
                if ctx.needs_redraw():
                    assert bytes(capture_buffer) == displayed, f"{names[-1]}: the previous image is not displayed"
            displayed = bytes(capture_buffer)
            frames.append(displayed)
        captures.append(frames)

        # Nothing is pending once the scene is released
        assert media.set_filename(load_media("city").filename) == 0
        assert ctx.draw(0) == 0
        assert ctx.set_scene(None) == 0
        assert ctx.needs_redraw() == 0
        del ctx

    assert len(set(captures[0])) == len(replacements)
    assert captures[0] == captures[1], "non-blocking frames differ"


def api_denied_node_live_change(width=320, height=240):
    """Check that live translation accepts literal values but rejects replacement with a node."""
    ctx = ngl.Context()
    ret = ctx.configure(ngl.Config(offscreen=True, width=width, height=height, backend=_backend))
    assert ret == 0

    root = ngl.Translate(ngl.Group())
    scene = ngl.Scene.from_params(root)

    # Check that we can live change but not into a node
    assert ctx.set_scene(scene) == 0
    assert root.set_vector(1, 2, 3) == 0
    assert root.set_vector(ngl.UniformVec3(value=(3, 2, 1))) != 0

    # Check that we can not live unplug a node from a live changeable parameter
    assert root.set_vector(ngl.UniformVec3(value=(7, 8, 9))) != 0


def api_livectls():
    """Check that live controls expose their node types and retain edited values after scene detachment."""
    # Build a scene and extract its live controls
    rng = random.Random(0)
    root = ngl.Group(
        children=[
            ngl.UniformBool(live_id="b"),
            ngl.UniformFloat(live_id="f"),
            ngl.UniformIVec3(live_id="iv3"),
            ngl.UserSwitch(
                ngl.Group(
                    children=[
                        ngl.UniformMat4(live_id="m4"),
                        ngl.UniformColor(live_id="clr"),
                        ngl.UniformQuat(as_mat4=True, live_id="rot"),
                    ]
                ),
                live_id="switch",
            ),
            ngl.Text(live_id="txt"),
        ]
    )
    scene = ngl.Scene.from_params(root)
    livectls = ngl.get_livectls(scene)
    assert len(livectls) == 8

    # Attach scene and run a dummy draw to make sure it's valid
    ctx = ngl.Context()
    ret = ctx.configure(ngl.Config(offscreen=True, width=16, height=16, backend=_backend))
    assert ret == 0
    assert ctx.set_scene(scene) == 0
    assert ctx.draw(0) == 0

    # Apply live changes on nodes previously tracked by get_livectls()
    values = dict(
        b=True,
        f=rng.uniform(-1, 1),
        iv3=[rng.randint(-100, 100) for _ in range(3)],
        switch=False,
        m4=[rng.uniform(-1, 1) for _ in range(16)],
        clr=(0.9, 0.3, 0.8),
        rot=(0.1, -0.2, 0.5, -0.3),
        txt="test string",
    )
    for live_id, value in values.items():
        node = livectls[live_id]["node"]
        node_type = livectls[live_id]["node_type"]
        assert node_type == node.__class__.__name__
        if node_type == "UserSwitch":
            node.set_enabled(value)
        elif node_type == "Text":
            node.set_text(value)
        elif hasattr(value, "__iter__"):
            node.set_value(*value)
        else:
            node.set_value(value)

    # Detach scene from context and grab all live controls again
    assert ctx.set_scene(None) == 0
    livectls = ngl.get_livectls(scene)

    # Inspect nodes to check if they were properly altered by the live changes
    for live_id, expected_value in values.items():
        value = livectls[live_id]["val"]
        node_type = livectls[live_id]["node_type"]
        if node_type == "Text":
            assert value == expected_value, (value, expected_value)
        elif hasattr(value, "__iter__"):
            assert all(math.isclose(v, e, rel_tol=1e-6) for v, e in zip(value, expected_value))
        else:
            assert math.isclose(value, expected_value, rel_tol=1e-6)


def api_reset_scene(width=320, height=240):
    """Check that a scene can be repeatedly detached and reattached between draws."""
    ctx = ngl.Context()
    ret = ctx.configure(ngl.Config(offscreen=True, width=width, height=height, backend=_backend))
    assert ret == 0
    draw = _get_scene()
    assert ctx.set_scene(draw) == 0
    ctx.draw(0)
    assert ctx.set_scene(None) == 0
    ctx.draw(1)
    assert ctx.set_scene(draw) == 0
    ctx.draw(2)
    assert ctx.set_scene(None) == 0
    ctx.draw(3)


def api_rejected_request_keeps_the_context(width=16, height=16):
    """Check that a rejected resize leaves the context usable for drawing and scene reassignment."""
    scene = _get_scene()

    capture_buffer = bytearray(width * height * 4)
    ctx = ngl.Context()
    assert (
        ctx.configure(
            ngl.Config(
                offscreen=True,
                width=width,
                height=height,
                backend=_backend,
                capture_buffer=capture_buffer,
            )
        )
        == 0
    )
    assert ctx.set_scene(scene) == 0
    assert ctx.draw(0) == 0

    # Resizing is refused while a capture buffer is set, whatever the backend
    assert ctx.resize(width * 2, height * 2) != 0

    # Context must still be usable
    assert ctx.draw(1) == 0
    assert ctx.set_scene(None) == 0
    assert ctx.set_scene(scene) == 0
    assert ctx.draw(2) == 0
    assert ctx.release_detached_resources() == 0

    del ctx
    del scene


def api_backend_config(width=16, height=16):
    """Check that backend-specific configuration requires a matching explicit backend and valid sharing options."""
    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(
            offscreen=True,
            width=width,
            height=height,
            backend_config=ngl.ConfigGL(),
        )
    )
    assert ret != 0
    del ctx

    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(
            offscreen=True,
            width=width,
            height=height,
            backend=_backend,
            backend_config=ngl.ConfigGL(),
        )
    )
    if _backend in (ngl.Backend.OPENGL, ngl.Backend.OPENGLES):
        assert ret == 0
        assert ctx.set_scene(_get_scene()) == 0
        assert ctx.draw(0) == 0
    else:
        assert ret != 0
    del ctx

    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(
            offscreen=True,
            width=width,
            height=height,
            backend=_backend,
            backend_config=ngl.ConfigGL(shared_context=0xBAD),
            shared_gpu_ctx=0xBAD,
        )
    )
    assert ret != 0
    del ctx


def api_shader_init_fail(width=320, height=240):
    """Check that repeated shader initialization failures leave the context usable."""
    ctx = ngl.Context()
    ret = ctx.configure(ngl.Config(offscreen=True, width=width, height=height, backend=_backend))
    assert ret == 0

    draw = ngl.Draw(ngl.Quad(), ngl.Program(vertex="<bug>", fragment="<bug>"))
    scene = ngl.Scene.from_params(draw)

    assert ctx.set_scene(scene) != 0
    assert ctx.set_scene(scene) != 0  # another try to make sure the state stays consistent
    assert ctx.draw(0) == 0


def _check_paints(fill_paint, stroke_paint, width=256, height=256):
    ctx = ngl.Context()
    ret = ctx.configure(ngl.Config(offscreen=True, width=width, height=height, backend=_backend))
    assert ret == 0
    rect = ngl.DrawRect2D(
        rect=(0, 0, width, height),
        fill=fill_paint,
        stroke=ngl.Stroke2D(
            paint=stroke_paint,
            width=8.0,
        ),
    )
    canvas = ngl.Canvas2D(width=width, height=height, children=[rect])
    scene = ngl.Scene.from_params(canvas)
    return ctx.set_scene(scene)


def api_paint_fill_and_stroke_shared():
    """Check that scene initialization accepts one paint shared by fill and stroke."""
    paint = ngl.ColorPaint(color=(1.0, 0.0, 0.0, 1.0))
    assert _check_paints(paint, paint) == 0

    paint = ngl.CustomPaint(
        glsl="vec4 main(const ngl_FragmentInput frag) { return tex_sample(frag) * color; }",
        resources={"color": ngl.UniformVec4(), "tex": ngl.Texture2D(width=4, height=4)},
    )
    assert _check_paints(paint, paint) == 0

    # The header is declared once
    paint = ngl.CustomPaint(
        glsl="vec4 shade(vec4 c) { return c * 0.5; }\n"
        + "vec4 main(const ngl_FragmentInput frag) { return shade(color); }",
        resources={"color": ngl.UniformVec4()},
    )
    assert _check_paints(paint, paint) == 0


def api_paint_fill_and_stroke_resource_clash():
    """Check that fill and stroke reject a shared resource name bound to different nodes."""
    color = ngl.UniformVec4()
    fill_paint = ngl.CustomPaint(
        glsl="vec4 main(const ngl_FragmentInput frag) { return color; }", resources={"color": color}
    )
    stroke_paint = ngl.CustomPaint(
        glsl="vec4 main(const ngl_FragmentInput frag) { return color * 0.5; }", resources={"color": color}
    )
    assert _check_paints(fill_paint, stroke_paint) == 0

    stroke_paint = ngl.CustomPaint(
        glsl="vec4 main(const ngl_FragmentInput frag) { return color; }", resources={"color": ngl.UniformVec4()}
    )
    assert _check_paints(fill_paint, stroke_paint) != 0

    stroke_paint = ngl.CustomPaint(
        glsl="vec4 main(const ngl_FragmentInput frag) { return stroke_color; }",
        resources={"stroke_color": ngl.UniformVec4()},
    )
    assert _check_paints(fill_paint, stroke_paint) == 0


def api_custompaint_texture(width=64, height=64):
    """Check that custom paint texture sampling matches TexturePaint under scaling and content transforms.

    Explicit resource textures cover the rectangle unchanged by content
    transforms.
    """
    capture_buffer = bytearray(width * height * 4)
    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(
            offscreen=True,
            width=width,
            height=height,
            backend=_backend,
            capture_buffer=capture_buffer,
        )
    )
    assert ret == 0

    def pattern(w, h, seed):
        data = array.array("B")
        for y in range(h):
            for x in range(w):
                data.extend(((x * 37 + seed) & 255, (y * 23 + seed) & 255, ((x ^ y) * 11 + seed) & 255, 255))
        return ngl.Texture2D(width=w, height=h, data_src=ngl.BufferUBVec4(data=data))

    # TexturePaint's own shader, with its default wrap="discard"
    show_texture = """
        vec4 main(const ngl_FragmentInput frag) {
            if (any(lessThan(ngl_texture_uv(frag), vec2(0.0))) || any(greaterThan(ngl_texture_uv(frag), vec2(1.0))))
                return vec4(0.0);
            return ngl_texture_sample(frag);
        }
    """

    def render(fill, stroke, **content):
        rect = ngl.DrawRect2D(
            rect=(8, 8, width - 16, height - 16),
            fill=fill,
            stroke=ngl.Stroke2D(paint=stroke, width=6.0, alignment="inside"),
            **content,
        )
        canvas = ngl.Canvas2D(width=width, height=height, children=[rect])
        assert ctx.set_scene(ngl.Scene.from_params(canvas, width=width, height=height)) == 0
        assert ctx.draw(0.0) == 0
        return bytes(capture_buffer)

    # The same through ngl_texture_uv() at the rect UV, mapped explicitly
    show_mapped = """
        vec4 main(const ngl_FragmentInput frag) {
            vec2 uv = ngl_texture_uv(frag, frag.rect_uv);
            if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))))
                return vec4(0.0);
            return ngl_texvideo(ngl_texture, (ngl_texture_coord_matrix * vec4(uv, 0.0, 1.0)).xy);
        }
    """

    for content in (
        {},
        {"content_zoom": 2.0, "content_translate": (0.25, -0.125)},
        {"content_orientation": 90.0, "content_translate": (0.1, 0.0)},
    ):
        for scaling in ("none", "fit", "fill"):
            expected = render(
                ngl.TexturePaint(texture=pattern(8, 4, 0), scaling=scaling),
                ngl.TexturePaint(texture=pattern(4, 8, 128), scaling=scaling),
                **content,
            )
            custom = render(
                ngl.CustomPaint(glsl=show_texture, texture=pattern(8, 4, 0), scaling=scaling),
                ngl.CustomPaint(glsl=show_texture, texture=pattern(4, 8, 128), scaling=scaling),
                **content,
            )
            assert custom == expected, (content, scaling)
            mapped = render(
                ngl.CustomPaint(glsl=show_mapped, texture=pattern(8, 4, 0), scaling=scaling),
                ngl.CustomPaint(glsl=show_mapped, texture=pattern(4, 8, 128), scaling=scaling),
                **content,
            )
            assert mapped == expected, (content, scaling)

    # A resource covers the rect as is, whatever the content transform
    def render_resource(**content):
        paint = ngl.CustomPaint(
            glsl="vec4 main(const ngl_FragmentInput frag) { return grain_sample(frag); }",
            texture=pattern(8, 4, 0),
            scaling="fill",
            resources={"grain": pattern(4, 4, 64)},
        )
        return render(paint, ngl.ColorPaint(color=(0.0, 0.0, 0.0, 1.0)), **content)

    assert render_resource() == render_resource(content_zoom=2.0, content_translate=(0.25, 0.25))

    assert ctx.set_scene(None) == 0


def _create_trf(scene, start, end, prefetch_time=None):
    trf = ngl.TimeRangeFilter(scene, start, end)
    if prefetch_time is not None:
        trf.set_prefetch_time(prefetch_time)
    return trf


def _create_trf_subgraph(start):
    texture = ngl.Texture2D(width=64, height=64, min_filter="nearest", mag_filter="nearest")
    # A subgraph using a RTT will produce a clear crash if its draw is called without a prefetch
    rtt = ngl.RenderToTexture(ngl.Identity(), clear_color=(1.0, 0.0, 0.0, 1.0), color_textures=[texture])
    draw = ngl.DrawTexture(texture=texture)
    group = ngl.Group(children=[rtt, draw])
    return _create_trf(group, start, start + 1)


def _create_trf_scene(start, end, keep_active=False):
    trf_start = _create_trf(_create_trf_subgraph(start), start, start + 1)

    # This group could be any node as long as it has no prefetch/release callback
    group = ngl.Group(children=[_create_trf_subgraph(start)])
    trf_end = _create_trf(group, end - 1.0, end + 1.0)

    children = [trf_start, trf_end]

    if keep_active:
        # This TimeRangeFilter keeps the underyling graph active while preventing
        # the update/draw operations to descent into the graph for the [start, end]
        # time interval
        offset = 10.0
        prefetch_time = offset + end - start
        keep_active_group = ngl.Group(children=[_create_trf_subgraph(start)])
        trf_keep_active = _create_trf(keep_active_group, end + offset, end + offset + 1.0, prefetch_time)
        children += [trf_keep_active]

    root = ngl.Group(children=children)
    return ngl.Scene.from_params(root)


def api_trf_seek(width=320, height=240):
    """Check that seeking forward, backward and forward again succeeds across nested time ranges.

    Use a graph where render-to-texture and draw nodes share a texture,
    forming a diamond. The time sequence is chosen to expose resource release
    or prefetch errors when entering and leaving the time ranges.
    """
    ctx = ngl.Context()
    ret = ctx.configure(ngl.Config(offscreen=True, width=width, height=height, backend=_backend))
    assert ret == 0

    start = 0.0
    end = 10.0
    scene = _create_trf_scene(start, end)
    ret = ctx.set_scene(scene)
    assert ret == 0

    # The following time sequence is designed to create an inconsistent time state
    assert ctx.draw(end) == 0
    assert ctx.draw(start) == 0
    assert ctx.draw(end) == 0


def api_trf_seek_keep_alive(width=320, height=240):
    """Check that seeking across nested time ranges succeeds with nodes kept active by prefetching.

    Use the same time sequence and diamond-shaped subgraphs as api_trf_seek
    to detect resource release or prefetch errors. An additional time range
    keeps nodes active without updating or drawing them.
    """
    ctx = ngl.Context()
    ret = ctx.configure(ngl.Config(offscreen=True, width=width, height=height, backend=_backend))
    assert ret == 0

    start = 0.0
    end = 10.0
    scene = _create_trf_scene(start, end, True)
    ret = ctx.set_scene(scene)
    assert ret == 0

    # The following time sequence is designed to create an inconsistent time state
    assert ctx.draw(end) == 0
    assert ctx.draw(start) == 0
    assert ctx.draw(end) == 0


def _is_active(ctx, t, label):
    """Return whether the node with the given label is active at time t."""
    dot = ctx.dot(t).decode()
    lines = [line for line in dot.splitlines() if f"<i>{label}</i>" in line]
    assert len(lines) == 1
    return 'color="#333333"' not in lines[0]


def api_timerange_loop_prefetch(width=16, height=16):
    """Check that loop ranges keep or prefetch media before it is needed again.

    Ranges covering the loop start stay active. Other ranges are prefetched
    before playback reaches them. Loop edits also take effect while playback
    is paused at an unchanged scene time, and non-finite endpoints are rejected.
    """
    ctx = ngl.Context()
    ret = ctx.configure(ngl.Config(offscreen=True, width=width, height=height, backend=_backend))
    assert ret == 0

    m0 = load_media("mire")
    media = ngl.Media(m0.filename, label="media_3d")
    texture = ngl.Texture2D(data_src=media)
    media_2d = ngl.Media(m0.filename, label="media_2d")
    texture_2d = ngl.Texture2D(data_src=media_2d)
    rect = ngl.DrawRect2D(rect=(0, 0, width, height), fill=ngl.TexturePaint(texture=texture_2d))
    root = ngl.Group(
        children=[
            ngl.TimeRangeFilter(ngl.DrawTexture(texture), start=0, end=1, prefetch_time=0.5),
            ngl.Canvas2D(
                width=width,
                height=height,
                children=[ngl.TimeRangeFilter2D(rect, start=0.25, end=1, prefetch_time=0.5)],
            ),
        ]
    )
    assert ctx.set_scene(ngl.Scene.from_params(root, duration=4)) == 0

    # Without looping, both media nodes become inactive after their ranges end.
    assert _is_active(ctx, 0.5, "media_3d")
    assert _is_active(ctx, 0.5, "media_2d")
    assert not _is_active(ctx, 3.8, "media_3d")
    assert not _is_active(ctx, 3.8, "media_2d")

    # media_3d stays active; media_2d prefetch starts at 4 + 0.25 - 0.5.
    assert ctx.set_loop_range(0, 4) == 0
    assert _is_active(ctx, 0.0, "media_3d")
    assert _is_active(ctx, 2.0, "media_3d")
    assert _is_active(ctx, 3.4, "media_3d")
    assert not _is_active(ctx, 2.0, "media_2d")
    assert not _is_active(ctx, 3.6, "media_2d")
    assert _is_active(ctx, 3.8, "media_2d")

    # At the loop end, both media nodes are inactive.
    assert not _is_active(ctx, 4.0, "media_3d")
    assert not _is_active(ctx, 4.0, "media_2d")

    # Looping over [0.5,4): the loop starts with both of them
    assert ctx.set_loop_range(0.5, 4) == 0
    assert _is_active(ctx, 3.4, "media_3d")
    assert _is_active(ctx, 3.4, "media_2d")

    # Looping over [1,4): the loop never comes back to them
    assert ctx.set_loop_range(1, 4) == 0
    assert not _is_active(ctx, 3.8, "media_3d")
    assert not _is_active(ctx, 3.8, "media_2d")

    # Looping over [0,0.25): the playback never gets to media_2d, which starts
    # at the end of the loop
    assert ctx.set_loop_range(0, 0.25) == 0
    assert _is_active(ctx, 0.1, "media_3d")
    assert not _is_active(ctx, 0.1, "media_2d")

    # Change either end or disable the loop while playback is paused.
    for start, end, active_3d, active_2d in (
        (0, 4, True, True),
        (0, 5, True, False),
        (0, 4, True, True),
        (1, 4, False, False),
        (0.5, 4, True, True),
        (0, 0, False, False),
        (0, 4, True, True),
        (4, 0, False, False),
    ):
        assert ctx.set_loop_range(start, end) == 0
        assert _is_active(ctx, 3.8, "media_3d") == active_3d
        assert _is_active(ctx, 3.8, "media_2d") == active_2d

    assert ctx.set_loop_range(0, math.nan) < 0
    assert ctx.set_loop_range(math.nan, 4) < 0
    assert ctx.set_loop_range(0, math.inf) < 0
    assert ctx.set_loop_range(-math.inf, 4) < 0


def api_media_loop_range(width=32, height=24):
    """Check that looping renders the same frames as seeking to the same scene times.

    Cover time remapping, held frames, loop edits and media restricted by a
    parent time range.
    """
    m0 = load_media("mire")

    def get_ctx(keyframes, time_offset, loop_range, range_start, range_end=-1):
        capture_buffer = bytearray(width * height * 4)
        ctx = ngl.Context()
        config = ngl.Config(offscreen=True, width=width, height=height, backend=_backend, capture_buffer=capture_buffer)
        assert ctx.configure(config) == 0
        time_anim = (
            ngl.AnimatedTime([ngl.AnimKeyFrameFloat(t, value) for t, value in keyframes], time_offset=time_offset)
            if keyframes
            else None
        )
        texture = ngl.Texture2D(data_src=ngl.Media(m0.filename, time_anim=time_anim))
        node = ngl.DrawTexture(texture)
        if range_start is not None:
            node = ngl.TimeRangeFilter(node, start=range_start, end=range_end)
        assert ctx.set_scene(ngl.Scene.from_params(node, duration=m0.duration)) == 0
        if loop_range is not None:
            assert ctx.set_loop_range(loop_range[0] / 30, loop_range[1] / 30) == 0
        return ctx, capture_buffer

    # The remapped media starts at 2s on the timeline, 8s into the file
    remapped = ((2, 8), (12, 18))
    held_end = ((0, 0), (1, 1), (2, 1))
    held_middle = (*held_end, (3, 2))
    interior_hold = ((0, 8), (1, 9), (2, 9), (3, 10))
    rounded_hold = ((0, 8), (1, 8.99999), (2, 8.99999), (3, 10))
    # Loop ranges in 1/30s, played 2.5 times each. Key frames at 0 (IDR) and
    # 8.333 (CRA).
    for keyframes, time_offset, loop_ranges, range_start in (
        (None, 0, ((15, 45),), None),
        (None, 0, ((258, 282),), None),
        (None, 0, ((237, 264),), None),
        (remapped, 0, ((75, 99),), None),
        (None, 0, ((15, 45), (24, 36)), None),
        (remapped, 0, ((75, 99), (69, 111)), None),
        # The parent starts at 1s, so the decoder loop starts there too.
        (None, 0, ((15, 75),), 1),
        # The held frame is needed before the scene loop ends, even though
        # its media time equals the mapped loop end.
        (held_end, 0, ((0, 60),), None),
        (held_middle, 0, ((0, 45), (0, 90), (0, 60)), None),
        (interior_hold, 0, ((0, 45), (0, 60), (0, 90)), None),
        (((0, 8), (1, 9), (2, 9)), 2, ((60, 120),), None),
        # These media times round up to the frame at 1s. Extending the loop
        # by only one microsecond would still exclude it.
        (((0, 0), (1, 0.99999), (2, 0.99999), (3, 2)), 0, ((0, 60),), None),
        (((0, 0.123456), (1, 0.99999), (2, 0.99999), (3, 2)), 0, ((0, 60),), None),
        # Also cover a loop entirely within the hold, which does not advance
        # the media time.
        (rounded_hold, 0, ((0, 60), (30, 60)), None),
    ):
        ctx_loop, capture_loop = get_ctx(keyframes, time_offset, loop_ranges[0], range_start)
        ctx_ref, capture_ref = get_ctx(keyframes, time_offset, None, range_start)
        k = loop_ranges[0][0]
        for i, (start, end) in enumerate(loop_ranges):
            if i:
                assert ctx_loop.set_loop_range(start / 30, end / 30) == 0
            for _ in range((end - start) * 5 // 2):
                if k >= end:
                    k = start
                t = k / 30
                assert ctx_loop.draw(t) == 0
                assert ctx_ref.draw(t) == 0
                assert capture_loop == capture_ref, f"loop [{start / 30},{end / 30}) at t={t}"
                k += 1
        del ctx_loop
        del ctx_ref

    # Requests just before the parent range ends can round up to the next
    # frame. The decoder loop must keep that frame available on every pass.
    for keyframes in (None, ((0, 8), (2, 10))):
        for end in (0.99999, 1.0):
            ctx_loop, capture_loop = get_ctx(keyframes, 0, (0, 60), 0, end)
            ctx_ref, capture_ref = get_ctx(keyframes, 0, None, 0, end)
            times = [k / 30 for k in range(30)] + [0.99998, end, 1.5]
            for _ in range(3):
                for t in times:
                    assert ctx_loop.draw(t) == 0
                    assert ctx_ref.draw(t) == 0
                    assert capture_loop == capture_ref, f"parent range [0,{end}) at t={t}, keyframes={keyframes}"
            del ctx_loop
            del ctx_ref


def api_media_remap_change(width=32, height=24):
    """Check that live time-remapping edits render the same frames as media created with the new mapping.

    Change both the scene times and the portion of the media being played,
    with and without looping. The player must follow these edits without
    being opened again.
    """
    m0 = load_media("mire")

    def get_ctx(keyframes, loop_range):
        capture_buffer = bytearray(width * height * 4)
        ctx = ngl.Context()
        config = ngl.Config(offscreen=True, width=width, height=height, backend=_backend, capture_buffer=capture_buffer)
        assert ctx.configure(config) == 0
        kfs = [ngl.AnimKeyFrameFloat(t, value) for t, value in keyframes]
        texture = ngl.Texture2D(data_src=ngl.Media(m0.filename, time_anim=ngl.AnimatedTime(kfs)))
        assert ctx.set_scene(ngl.Scene.from_params(ngl.DrawTexture(texture), duration=m0.duration)) == 0
        if loop_range is not None:
            assert ctx.set_loop_range(*loop_range) == 0
        return ctx, capture_buffer, kfs

    initial = ((0, 8), (2, 10))
    for keyframes, loop_range in (
        # Another part of the media
        (((0, 8.5), (2, 10.5)), None),
        (((0, 8.5), (2, 10.5)), (0, 2)),
        # The same part at other times
        (((0.5, 8), (2.5, 10)), (0, 2.5)),
        # The same media at the same times, the part played starting later
        (((0.5, 8.5), (2.5, 10.5)), (0, 2.5)),
        # Back to the start of the media
        (((0, 0), (2, 2)), (0, 2)),
    ):
        ctx_live, capture_live, kfs = get_ctx(initial, loop_range)
        ctx_ref, capture_ref, _ = get_ctx(keyframes, loop_range)
        for k in range(15):
            assert ctx_live.draw(k / 30) == 0
        for kf, (t, value) in zip(kfs, keyframes):
            assert kf.set_time(t) == 0
            assert kf.set_value(value) == 0
        for k in range(15, 75):
            t = k / 30
            assert ctx_live.draw(t) == 0
            assert ctx_ref.draw(t) == 0
            assert capture_live == capture_ref, f"remapped to {keyframes} at t={t}"
        del ctx_live
        del ctx_ref


def api_media_missing(width=16, height=16):
    """Check that missing media does not make drawing fail during prefetch or within its visible range."""
    ctx = ngl.Context()
    ret = ctx.configure(ngl.Config(offscreen=True, width=width, height=height, backend=_backend))
    assert ret == 0

    media = ngl.Media("/nonexistent/media.mp4")
    draw = ngl.DrawTexture(ngl.Texture2D(data_src=media))
    scene = ngl.Group(children=[ngl.DrawColor(), ngl.TimeRangeFilter(draw, start=2, end=4)])
    assert ctx.set_scene(ngl.Scene.from_params(scene, duration=5)) == 0
    for t in (0.0, 1.5, 2.5, 3.5, 4.5):
        assert ctx.draw(t) == 0


def api_dot(width=320, height=240):
    """Check that ctx.dot() exports the scene graph at different scene times."""
    ctx = ngl.Context()
    ret = ctx.configure(ngl.Config(offscreen=True, width=width, height=height, backend=_backend))
    scene = _get_scene()
    assert ctx.set_scene(scene) == 0
    assert ctx.dot(0.0) is not None
    assert ctx.dot(1.0) is not None


def api_probing():
    """Check that backend enumeration and probing complete.

    Print their results for inspection; the available backends and capabilities
    depend on the platform and hardware.
    """
    backends = ngl.get_backends()
    probe = ngl.probe_backends()
    pprint.pprint(backends)
    pprint.pprint(probe)


def api_get_backend():
    """Check that a configured context reports its selected backend and capabilities.

    Queries before configuration must fail. Automatic selection must report a
    concrete default backend. Capabilities depend on the platform and hardware,
    so only check that they are present and print them for inspection.
    """
    ctx = ngl.Context()
    cfg = ngl.Config(offscreen=True, width=32, height=32, backend=_backend)
    try:
        backend = ctx.get_backend()
    except Exception:
        pass
    else:
        assert False
    ret = ctx.configure(cfg)
    assert ret == 0
    backend = ctx.get_backend()
    assert isinstance(backend["id"], ngl.Backend)
    if _backend == ngl.Backend.AUTO:
        assert backend["id"] != ngl.Backend.AUTO
        assert backend["is_default"] == True
    else:
        assert backend["id"] == _backend
    assert backend["caps"]
    pprint.pprint(backend)


def api_viewport():
    """Check that the viewport fits the scene aspect ratio and resets when the scene is detached."""
    ctx = ngl.Context()
    ret = ctx.configure(ngl.Config(offscreen=True, width=640, height=480, backend=_backend))
    assert ret == 0
    assert ctx.viewport == (0, 0, 640, 480)

    scene = ngl.Scene.from_params(ngl.Group(), width=320, height=360)
    ctx.set_scene(scene)
    assert ctx.viewport == (106, 0, 426, 480)

    ctx.set_scene(None)
    assert ctx.viewport == (0, 0, 640, 480)


def api_node_duplicate():
    """Check that duplicating a graph with default resource sharing allows scene creation from the original."""
    shared = ngl.UniformFloat(value=0.5)
    child1 = ngl.DrawColor(opacity=shared)
    child2 = ngl.DrawColor(opacity=shared)
    root = ngl.Group(children=[child1, child2])

    # Default: resources are shared, not duplicated
    dup = root.duplicate()
    scene = ngl.Scene.from_params(root)

    # The duplicate shares resource nodes, so it can't be put in a separate scene
    # (resources are already associated with scene_orig). Use duplicate_resources
    # for full independence.
    del scene


def api_node_duplicate_resources():
    """Check that duplicating resources creates a separate scene with identical serialization."""
    shared = ngl.UniformFloat(value=0.5)
    child1 = ngl.DrawColor(opacity=shared)
    child2 = ngl.DrawColor(opacity=shared)
    root = ngl.Group(children=[child1, child2])

    dup = root.duplicate(duplicate_resources=True)

    # With duplicate_resources, the duplicate is fully independent
    scene = ngl.Scene.from_params(root)
    scene_dup = ngl.Scene.from_params(dup)
    assert scene.serialize() == scene_dup.serialize()
    del scene
    del scene_dup


def api_scene_duplicate():
    """Check that scene duplication preserves metadata and serialization and can attach to a context."""
    shared = ngl.UniformFloat(value=0.75)
    root = ngl.Group(
        children=[
            ngl.DrawColor(opacity=shared),
            ngl.DrawColor(opacity=shared),
        ]
    )
    scene = ngl.Scene.from_params(root, duration=15.0, framerate=(30, 1), width=320, height=240)

    dup = scene.duplicate()

    # Verify parameters are preserved
    assert dup.duration == scene.duration
    assert dup.framerate == scene.framerate

    # Verify the graph is identical
    assert dup.serialize() == scene.serialize()

    # Verify the duplicate is independent: we can set both on different contexts
    ctx = ngl.Context()
    ret = ctx.configure(ngl.Config(offscreen=True, width=16, height=16, backend=_backend))
    assert ret == 0
    assert ctx.set_scene(dup) == 0
    del ctx


def api_scene_duplicate_with_ctx():
    """Check that a duplicate of an attached scene can be assigned to a separate context."""
    scene = _get_scene()
    ctx = ngl.Context()
    ret = ctx.configure(ngl.Config(offscreen=True, width=16, height=16, backend=_backend))
    assert ret == 0
    assert ctx.set_scene(scene) == 0

    # Duplicate while scene is attached to a context
    dup = scene.duplicate()
    assert dup.serialize() == scene.serialize()

    # Attach duplicate to a different context
    ctx2 = ngl.Context()
    ret = ctx2.configure(ngl.Config(offscreen=True, width=16, height=16, backend=_backend))
    assert ret == 0
    assert ctx2.set_scene(dup) == 0
    del ctx
    del ctx2


def api_transform_chain_check():
    """Check that scene creation rejects a camera transform chain without a terminal identity node."""
    invalid_chain = ngl.Translate(ngl.Rotate(ngl.Skew()))
    root = ngl.Camera(eye_transform=invalid_chain)
    try:
        ngl.Scene.from_params(root)
    except Exception:
        pass
    else:
        assert False


def _create_trf_scene_with_media(start, end):
    mi = load_media("city")
    media = ngl.Media(mi.filename)
    texture = ngl.Texture2D(data_src=media)
    draw = ngl.DrawTexture(texture=texture)
    group = ngl.Group(children=(draw,))
    trf = _create_trf(group, start, end)

    return ngl.Scene.from_params(trf)


def api_update_with_timeranges(width=320, height=240):
    """Check that ctx.update() succeeds across time ranges without changing captured pixels.

    Only ctx.draw() should change the captured image.
    """
    ngl.log_set_min_level(ngl.Log.VERBOSE)
    capture_buffer = bytearray(width * height * 4)
    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(
            offscreen=True,
            width=width,
            height=height,
            backend=_backend,
            capture_buffer=capture_buffer,
            clear_color=(0.0, 0.0, 0.0, 0.0),
        )
    )
    assert ret == 0

    start = 5.0
    end = 10.0
    scene = _create_trf_scene_with_media(start, end)
    assert ctx.set_scene(scene) == 0

    initial_hash = hashlib.md5(capture_buffer).hexdigest()
    assert ctx.update(start - 0.5) == 0
    assert initial_hash == hashlib.md5(capture_buffer).hexdigest()

    assert ctx.draw(start) == 0
    draw_hash = hashlib.md5(capture_buffer).hexdigest()
    assert initial_hash != draw_hash

    assert ctx.draw(end - 1.0) == 0
    assert draw_hash == hashlib.md5(capture_buffer).hexdigest()

    assert ctx.update(end + 1.5) == 0
    assert draw_hash == hashlib.md5(capture_buffer).hexdigest()

    assert ctx.draw(end + 1.5) == 0
    assert initial_hash == hashlib.md5(capture_buffer).hexdigest()

    assert ctx.update(end - 1.0) == 0
    assert initial_hash == hashlib.md5(capture_buffer).hexdigest()

    assert ctx.draw(end - 1.0) == 0
    assert draw_hash == hashlib.md5(capture_buffer).hexdigest()

    assert ctx.draw(0.0) == 0
    assert initial_hash == hashlib.md5(capture_buffer).hexdigest()


def api_bounding_box_before_draw(width=256, height=256):
    """Check that bounds and transform queries return zeros before drawing and computed values afterward."""
    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(
            offscreen=True,
            width=width,
            height=height,
            backend=_backend,
        )
    )
    assert ret == 0

    fill = ngl.ColorPaint(color=(1.0, 0.0, 0.0, 1.0))
    rect = ngl.DrawRect2D(rect=(0, 0, 100, 80), fill=fill, label="rect")
    group = ngl.Group2D(children=[rect], translate=(50, 30), label="group")
    canvas = ngl.Canvas2D(children=[group], width=width, height=height)

    # Query before set_scene: should return zeros without crashing
    box = rect.get_bounding_box()
    assert box["center"] == (0.0, 0.0)
    assert box["extent"] == (0.0, 0.0)

    pos = rect.get_global_position()
    assert pos == (0.0, 0.0)

    rot = rect.get_global_rotation()
    assert rot == 0.0

    scl = rect.get_global_scale()
    assert scl == (0.0, 0.0)

    m = rect.get_global_transform_matrix()
    assert all(v == 0.0 for v in m)

    # Same for group and canvas
    box = group.get_bounding_box()
    assert box["center"] == (0.0, 0.0)
    box = canvas.get_bounding_box()
    assert box["center"] == (0.0, 0.0)

    # Query after set_scene but before draw: should still return zeros
    scene = ngl.Scene.from_params(canvas, width=width, height=height)
    ret = ctx.set_scene(scene)
    assert ret == 0

    box = rect.get_bounding_box()
    assert box["center"] == (0.0, 0.0)

    pos = group.get_global_position()
    assert pos == (0.0, 0.0)

    # After draw: should return actual values
    ret = ctx.draw(0.0)
    assert ret == 0

    # rect (0,0,100,80) translated by (50,30): center=(100,70), extent=(50,40)
    box = rect.get_bounding_box()
    assert _is_close(box["center"][0], 100), f"center_x: {box['center'][0]} != 100"
    assert _is_close(box["center"][1], 70), f"center_y: {box['center'][1]} != 70"
    assert _is_close(box["extent"][0], 50), f"extent_x: {box['extent'][0]} != 50"
    assert _is_close(box["extent"][1], 40), f"extent_y: {box['extent'][1]} != 40"

    # group and canvas should have the same bounding box as the rect
    gbox = group.get_bounding_box()
    assert _is_close(gbox["center"][0], 100), f"group center_x: {gbox['center'][0]} != 100"
    assert _is_close(gbox["center"][1], 70), f"group center_y: {gbox['center'][1]} != 70"
    assert _is_close(gbox["extent"][0], 50), f"group extent_x: {gbox['extent'][0]} != 50"
    assert _is_close(gbox["extent"][1], 40), f"group extent_y: {gbox['extent'][1]} != 40"

    cbox = canvas.get_bounding_box()
    assert _is_close(cbox["center"][0], 100), f"canvas center_x: {cbox['center'][0]} != 100"
    assert _is_close(cbox["center"][1], 70), f"canvas center_y: {cbox['center'][1]} != 70"
    assert _is_close(cbox["extent"][0], 50), f"canvas extent_x: {cbox['extent'][0]} != 50"
    assert _is_close(cbox["extent"][1], 40), f"canvas extent_y: {cbox['extent'][1]} != 40"

    pos = group.get_global_position()
    assert _is_close(pos[0], 50), f"position_x: {pos[0]} != 50"
    assert _is_close(pos[1], 30), f"position_y: {pos[1]} != 30"

    ctx.set_scene(None)


def api_bounding_box(width=256, height=256):
    """Check that a translated rectangle and its ancestors report the same accumulated bounds."""
    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(
            offscreen=True,
            width=width,
            height=height,
            backend=_backend,
        )
    )
    assert ret == 0

    fill = ngl.ColorPaint(color=(1.0, 0.5, 0.0, 1.0))
    rect = ngl.DrawRect2D(rect=(0, 0, 100, 80), fill=fill, label="rect")
    group = ngl.Group2D(children=[rect], translate=(50, 30), label="group")
    canvas = ngl.Canvas2D(children=[group], width=width, height=height)

    scene = ngl.Scene.from_params(canvas, width=width, height=height)
    ret = ctx.set_scene(scene)
    assert ret == 0

    ret = ctx.draw(0.0)
    assert ret == 0

    def check_bbox(node, expected_center, expected_extent):
        box = node.get_bounding_box()
        assert _is_close(box["center"][0], expected_center[0]), f"center_x: {box['center'][0]} != {expected_center[0]}"
        assert _is_close(box["center"][1], expected_center[1]), f"center_y: {box['center'][1]} != {expected_center[1]}"
        assert _is_close(box["extent"][0], expected_extent[0]), f"extent_x: {box['extent'][0]} != {expected_extent[0]}"
        assert _is_close(box["extent"][1], expected_extent[1]), f"extent_y: {box['extent'][1]} != {expected_extent[1]}"

    # DrawRect2D: translated by (50,30), so center = (50+50, 30+40) = (100, 70), extent = (50, 40)
    check_bbox(rect, (100, 70), (50, 40))

    # Group2D: same as its only child
    check_bbox(group, (100, 70), (50, 40))

    # Canvas2D: same as its only child
    check_bbox(canvas, (100, 70), (50, 40))

    ctx.set_scene(None)


def api_2d_clip_layer_mask(width=64, height=64):
    """Check pixel values after clipping, applying layer opacity and masking with a texture."""

    def render(root):
        capture_buffer = bytearray(width * height * 4)
        ctx = ngl.Context()
        ret = ctx.configure(
            ngl.Config(
                offscreen=True,
                width=width,
                height=height,
                backend=_backend,
                clear_color=(0.0, 0.0, 0.0, 1.0),
                capture_buffer=capture_buffer,
            )
        )
        assert ret == 0
        scene = ngl.Scene.from_params(root, width=width, height=height)
        assert ctx.set_scene(scene) == 0
        assert ctx.draw(0.0) == 0
        assert ctx.set_scene(None) == 0
        return capture_buffer

    def pixel(buffer, x, y):
        offset = (y * width + x) * 4
        return buffer[offset : offset + 4]

    red = ngl.ColorPaint(color=(1.0, 0.0, 0.0, 1.0))
    clip = ngl.Clip2D(
        children=[ngl.DrawRect2D(rect=(0, 0, width, height), fill=red)],
        clip_rect=(16, 16, 32, 32),
        clip_corner_radius=(4, 4),
    )
    clip_buffer = render(ngl.Canvas2D(width=width, height=height, children=[clip]))
    assert pixel(clip_buffer, 32, 32)[0] > 250
    assert pixel(clip_buffer, 2, 2)[0] < 5

    layer = ngl.Layer2D(
        children=[ngl.DrawRect2D(rect=(0, 0, width, height), fill=red)],
        opacity=0.5,
    )
    layer_buffer = render(ngl.Canvas2D(width=width, height=height, children=[layer]))
    assert 100 < pixel(layer_buffer, 32, 32)[0] < 155

    mask_data = array.array("B")
    for _y in range(height):
        for x in range(width):
            mask_data.append(255 if x >= width // 2 else 0)
    mask = ngl.Texture2D(width=width, height=height, format="r8_unorm", data_src=ngl.BufferUByte(data=mask_data))
    masked = ngl.Mask2D(
        children=[ngl.DrawRect2D(rect=(0, 0, width, height), fill=red)],
        mask=mask,
        channel="red",
    )
    mask_buffer = render(ngl.Canvas2D(width=width, height=height, children=[masked]))
    assert pixel(mask_buffer, width // 4, height // 2)[0] < 5
    assert pixel(mask_buffer, 3 * width // 4, height // 2)[0] > 250


def api_2d_mask_children(width=64, height=64):
    """Check that Mask2D tracks live mask children and rejects a simultaneous mask texture."""
    capture_buffer = bytearray(width * height * 4)
    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(
            offscreen=True,
            width=width,
            height=height,
            backend=_backend,
            clear_color=(0.0, 0.0, 0.0, 1.0),
            capture_buffer=capture_buffer,
        )
    )
    assert ret == 0

    def red_at(x, y):
        return capture_buffer[(y * width + x) * 4]

    red = ngl.ColorPaint(color=(1.0, 0.0, 0.0, 1.0))
    white = ngl.ColorPaint(color=(1.0, 1.0, 1.0, 1.0))
    masked = ngl.Mask2D(children=[ngl.DrawRect2D(rect=(0, 0, width, height), fill=red)], channel="alpha")
    canvas = ngl.Canvas2D(width=width, height=height, children=[masked])
    assert ctx.set_scene(ngl.Scene.from_params(canvas, width=width, height=height)) == 0

    # No mask children: nothing shows
    assert ctx.draw(0.0) == 0
    assert red_at(width // 2, height // 2) < 5

    # A mask child added live shows the children where it is drawn
    left_half = ngl.DrawRect2D(rect=(0, 0, width // 2, height), fill=white)
    assert masked.add_mask_children(left_half) == 0
    assert ctx.draw(0.0) == 0
    assert red_at(width // 4, height // 2) > 250
    assert red_at(3 * width // 4, height // 2) < 5

    # ... and removed live
    assert masked.remove_mask_children(left_half) == 0
    assert ctx.draw(0.0) == 0
    assert red_at(width // 4, height // 2) < 5

    assert ctx.set_scene(None) == 0

    mask = ngl.Texture2D(width=1, height=1, data_src=ngl.BufferUBVec4(data=array.array("B", [255] * 4)))
    both = ngl.Mask2D(
        children=[ngl.DrawRect2D(rect=(0, 0, width, height), fill=red)],
        mask=mask,
        mask_children=[ngl.DrawRect2D(rect=(0, 0, width, height), fill=white)],
    )
    canvas = ngl.Canvas2D(width=width, height=height, children=[both])
    assert ctx.set_scene(ngl.Scene.from_params(canvas, width=width, height=height)) != 0


def api_2d_effect_crop(width=32, height=32):
    """Check that only Effect2D can retain bounds outside the canvas when cropping is disabled.

    Layer2D and Mask2D must always crop to the canvas.
    """
    ctx = ngl.Context()
    assert ctx.configure(ngl.Config(offscreen=True, width=width, height=height, backend=_backend)) == 0

    cases = (
        (ngl.Effect2D, {}, True),
        (ngl.Effect2D, {"crop": True}, True),
        (ngl.Effect2D, {"crop": False}, False),
        (ngl.Layer2D, {}, True),
        (ngl.Mask2D, {}, True),
    )
    for node_cls, params, cropped in cases:
        rect = ngl.DrawRect2D(rect=(2 * width, 0, width, height), fill=ngl.ColorPaint(color=(1, 0, 0, 1)))
        effect = node_cls(children=[rect], **params)
        canvas = ngl.Canvas2D(children=[effect], width=width, height=height)
        scene = ngl.Scene.from_params(canvas, width=width, height=height)
        assert ctx.set_scene(scene) == 0
        assert ctx.draw(0) == 0

        box = effect.get_bounding_box()
        if cropped:
            assert box["extent"][0] < 0 and box["extent"][1] < 0, (node_cls, params, box)
        else:
            assert box["extent"][0] > 0 and box["extent"][1] > 0, (node_cls, params, box)
        assert ctx.set_scene(None) == 0


def api_2d_effect_direct_passthrough(width=64, height=64):
    """Check that direct passthrough matches Group2D and switches back to shader processing when needed."""
    capture_buffer = bytearray(width * height * 4)
    ctx = ngl.Context()
    config = ngl.Config(offscreen=True, width=width, height=height, backend=_backend, capture_buffer=capture_buffer)
    assert ctx.configure(config) == 0

    def render(root, t=0.5):
        canvas = ngl.Canvas2D(width=width, height=height, children=[root])
        assert ctx.set_scene(ngl.Scene.from_params(canvas, duration=4.0, width=width, height=height)) == 0
        assert ctx.draw(t) == 0
        frame = bytes(capture_buffer)
        assert ctx.set_scene(None) == 0
        return frame

    # Overlapping children extend beyond the effect rect
    children = [
        ngl.DrawRect2D(rect=(8, 8, 32, 32), fill=ngl.ColorPaint(color=(0, 1, 0, 1))),
        ngl.DrawRect2D(rect=(24, 24, 32, 32), fill=ngl.ColorPaint(color=(0, 0, 1, 1))),
    ]
    texture = ngl.Texture2D(width=16, height=16, data_src=ngl.DrawColor(color=(0.5, 1, 1)))
    shader = ngl.Effect2DShader(
        glsl="vec4 main(const ngl_FragmentInput frag) { return ngl_texture_sample(frag).brga * tint_sample(frag); }",
        resources={"tint": texture},
        start=1.0,
        end=2.0,
    )
    params = dict(children=children, shaders=[shader], bounds="rect", rect=(16, 16, 32, 32), opacity=0.5)
    direct = ngl.Effect2D(**params, direct_passthrough=True)
    offscreen = ngl.Effect2D(**params)

    # Direct rendering ignores the rect and applies opacity to each child
    plain = render(ngl.Group2D(children=children, opacity=0.5))
    running = render(offscreen, 1.5)
    assert running != plain
    assert render(offscreen) != plain
    assert render(direct) == plain
    assert direct.set_enabled(False) == 0
    assert render(direct, 1.5) == plain
    assert direct.set_enabled(True) == 0

    nested = ngl.Effect2D(children=[direct], direct_passthrough=True)
    assert render(nested) == plain
    assert render(nested, 1.5) == running

    # Live range edits switch paths and reuse the shader's texture resource
    canvas = ngl.Canvas2D(width=width, height=height, children=[direct])
    assert ctx.set_scene(ngl.Scene.from_params(canvas, duration=4.0, width=width, height=height)) == 0
    for start, end, expected in ((1.0, 2.0, running), (2.0, 3.0, plain), (1.0, 2.0, running), (0.0, 1.0, plain)):
        shader.set_range(start, end)
        assert ctx.draw(1.5) == 0
        assert bytes(capture_buffer) == expected, (start, end)
    assert ctx.set_scene(None) == 0


def api_2d_effect_direct_passthrough_formats(width=64, height=64):
    """Check that direct passthrough matches offscreen rendering across texture formats.

    Sample channels absent from the target format and include a floating-point
    target. The shader copies the sampled channel into red for comparison.
    """
    capture_buffer = bytearray(width * height * 4)
    ctx = ngl.Context()
    config = ngl.Config(offscreen=True, width=width, height=height, backend=_backend, capture_buffer=capture_buffer)
    assert ctx.configure(config) == 0

    def render(format, channel, direct):
        # Float targets may not support linear filtering
        texture = ngl.Texture2D(width=width, height=height, format=format, min_filter="nearest", mag_filter="nearest")
        alpha = 0.5 if channel == "a" else 1.0
        child = ngl.DrawRect2D(rect=(16, 16, 32, 32), fill=ngl.ColorPaint(color=(0.0, 1.0, 1.0, alpha)))
        # Move the sampled channel into red, which all target formats retain.
        shader = ngl.Effect2DShader(
            glsl=(
                "vec4 main(const ngl_FragmentInput frag) { "
                f"return vec4(ngl_texture_sample(frag).{channel}, 0.0, 0.0, 1.0); }}"
            ),
            start=1.0,
            end=2.0,
        )
        effect = ngl.Effect2D(children=[child], shaders=[shader], direct_passthrough=direct)
        canvas = ngl.Canvas2D(width=width, height=height, children=[effect])
        rtt = ngl.RenderToTexture(canvas, [texture])
        root = ngl.Group(children=[rtt, ngl.DrawTexture(texture)])
        assert ctx.set_scene(ngl.Scene.from_params(root, duration=4.0, width=width, height=height)) == 0
        frames = []
        for t in (0.5, 1.5, 2.5):
            assert ctx.draw(t) == 0
            frames.append(bytes(capture_buffer))
        assert ctx.set_scene(None) == 0
        return frames

    cases = (
        ("r8_unorm", "g"),
        ("r8g8_unorm", "b"),
        ("r8g8_unorm", "a"),
        ("r8g8b8a8_unorm", "a"),
        ("r32g32b32a32_sfloat", "g"),
    )
    center = (height // 2 * width + width // 2) * 4
    for format, channel in cases:
        expected = render(format, channel, False)
        assert _is_close(expected[1][center], 128 if channel == "a" else 255), (format, channel)
        assert render(format, channel, True) == expected, (format, channel)


def api_bounding_box_timerangefilter2d(width=256, height=256):
    """Check that an active TimeRangeFilter2D reports the bounds of its child."""
    ctx = ngl.Context()
    assert ctx.configure(ngl.Config(offscreen=True, width=width, height=height, backend=_backend)) == 0

    rect = ngl.DrawRect2D(rect=(10, 20, 100, 80), fill=ngl.ColorPaint(color=(1.0, 0.0, 0.0, 1.0)))
    trf = ngl.TimeRangeFilter2D(rect, start=0.0, end=2.0)
    canvas = ngl.Canvas2D(children=[trf], width=width, height=height)
    assert ctx.set_scene(ngl.Scene.from_params(canvas, width=width, height=height, duration=3)) == 0
    assert ctx.draw(1.0) == 0

    box = trf.get_bounding_box()
    assert box == rect.get_bounding_box(), f"{box} != {rect.get_bounding_box()}"
    assert _is_close(box["center"][0], 60) and _is_close(box["center"][1], 60), box
    assert _is_close(box["extent"][0], 50) and _is_close(box["extent"][1], 40), box


def api_bounding_box_drawrect2d(width=256, height=256):
    """Check that group scaling changes the rectangle bounds reported by the child and its ancestors."""
    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(
            offscreen=True,
            width=width,
            height=height,
            backend=_backend,
        )
    )
    assert ret == 0

    fill = ngl.ColorPaint(color=(1.0, 0.0, 0.0, 1.0))
    rect = ngl.DrawRect2D(rect=(0, 0, 100, 80), fill=fill, label="rect")
    group = ngl.Group2D(children=[rect], scale=(2.0, 0.5), anchor=(0, 0))
    canvas = ngl.Canvas2D(children=[group], width=width, height=height)

    scene = ngl.Scene.from_params(canvas, width=width, height=height)
    ret = ctx.set_scene(scene)
    assert ret == 0

    ret = ctx.draw(0.0)
    assert ret == 0

    # rect (0,0,100,80) scaled by (2.0, 0.5) around anchor (0,0)
    # center = (100*2/2, 80*0.5/2) = (100, 20), extent = (100, 20)
    box = rect.get_bounding_box()
    assert _is_close(box["center"][0], 100), f"center_x: {box['center'][0]} != 100"
    assert _is_close(box["center"][1], 20), f"center_y: {box['center'][1]} != 20"
    assert _is_close(box["extent"][0], 100), f"extent_x: {box['extent'][0]} != 100"
    assert _is_close(box["extent"][1], 20), f"extent_y: {box['extent'][1]} != 20"

    # Group2D and Canvas should have the same AABB
    gbox = group.get_bounding_box()
    assert _is_close(gbox["center"][0], 100), f"group center_x: {gbox['center'][0]} != 100"
    assert _is_close(gbox["center"][1], 20), f"group center_y: {gbox['center'][1]} != 20"
    assert _is_close(gbox["extent"][0], 100), f"group extent_x: {gbox['extent'][0]} != 100"
    assert _is_close(gbox["extent"][1], 20), f"group extent_y: {gbox['extent'][1]} != 20"

    cbox = canvas.get_bounding_box()
    assert _is_close(cbox["center"][0], 100), f"canvas center_x: {cbox['center'][0]} != 100"
    assert _is_close(cbox["center"][1], 20), f"canvas center_y: {cbox['center'][1]} != 20"
    assert _is_close(cbox["extent"][0], 100), f"canvas extent_x: {cbox['extent'][0]} != 100"
    assert _is_close(cbox["extent"][1], 20), f"canvas extent_y: {cbox['extent'][1]} != 20"

    ctx.set_scene(None)


def api_bounding_box_offscreen_canvas(width=256, height=256):
    """Check that offscreen canvas contents do not enlarge ancestor bounds."""
    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(
            offscreen=True,
            width=width,
            height=height,
            backend=_backend,
        )
    )
    assert ret == 0

    fill = ngl.ColorPaint(color=(1.0, 0.0, 0.0, 1.0))
    rect = ngl.DrawRect2D(rect=(100, 100, 50, 50), fill=fill, label="rect")

    # Offscreen children render only to the texture, so the canvas has no screen bounds.
    texture = ngl.Texture2D(width=64, height=64)
    offscreen = ngl.OffscreenCanvas2D(
        children=[ngl.DrawRect2D(rect=(0, 0, 64, 64), fill=fill)],
        width=0,
        height=0,
        color_textures=[texture],
        label="offscreen",
    )

    group = ngl.Group2D(children=[rect, offscreen], label="group")
    canvas = ngl.Canvas2D(children=[group], width=width, height=height)

    scene = ngl.Scene.from_params(canvas, width=width, height=height)
    ret = ctx.set_scene(scene)
    assert ret == 0

    ret = ctx.draw(0.0)
    assert ret == 0

    group_bbox = group.get_bounding_box()
    assert _is_close(group_bbox["center"][0], 125), f"group center_x: {group_bbox['center'][0]} != 125"
    assert _is_close(group_bbox["center"][1], 125), f"group center_y: {group_bbox['center'][1]} != 125"
    assert _is_close(group_bbox["extent"][0], 25), f"group extent_x: {group_bbox['extent'][0]} != 25"
    assert _is_close(group_bbox["extent"][1], 25), f"group extent_y: {group_bbox['extent'][1]} != 25"

    ctx.set_scene(None)


def api_bounding_box_multiple_children(width=256, height=256):
    """Check that group and canvas bounds enclose the union of their child rectangles."""
    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(
            offscreen=True,
            width=width,
            height=height,
            backend=_backend,
        )
    )
    assert ret == 0

    fill = ngl.ColorPaint(color=(1.0, 0.0, 0.0, 1.0))
    # Two non-overlapping rects:
    # r0 at (10, 20, 40, 30) → center=(30, 35), extent=(20, 15), spans x=[10,50], y=[20,50]
    # r1 at (100, 80, 60, 40) → center=(130, 100), extent=(30, 20), spans x=[100,160], y=[80,120]
    r0 = ngl.DrawRect2D(rect=(10, 20, 40, 30), fill=fill, label="r0")
    r1 = ngl.DrawRect2D(rect=(100, 80, 60, 40), fill=fill, label="r1")
    group = ngl.Group2D(children=[r0, r1], label="group")
    canvas = ngl.Canvas2D(children=[group], width=width, height=height)

    scene = ngl.Scene.from_params(canvas, width=width, height=height)
    ret = ctx.set_scene(scene)
    assert ret == 0

    ret = ctx.draw(0.0)
    assert ret == 0

    # Individual rects
    box0 = r0.get_bounding_box()
    assert _is_close(box0["center"][0], 30), f"r0 center_x: {box0['center'][0]} != 30"
    assert _is_close(box0["center"][1], 35), f"r0 center_y: {box0['center'][1]} != 35"
    assert _is_close(box0["extent"][0], 20), f"r0 extent_x: {box0['extent'][0]} != 20"
    assert _is_close(box0["extent"][1], 15), f"r0 extent_y: {box0['extent'][1]} != 15"

    box1 = r1.get_bounding_box()
    assert _is_close(box1["center"][0], 130), f"r1 center_x: {box1['center'][0]} != 130"
    assert _is_close(box1["center"][1], 100), f"r1 center_y: {box1['center'][1]} != 100"
    assert _is_close(box1["extent"][0], 30), f"r1 extent_x: {box1['extent'][0]} != 30"
    assert _is_close(box1["extent"][1], 20), f"r1 extent_y: {box1['extent'][1]} != 20"

    # Union: x=[10,160] → center_x=85, extent_x=75; y=[20,120] → center_y=70, extent_y=50
    gbox = group.get_bounding_box()
    assert _is_close(gbox["center"][0], 85), f"group center_x: {gbox['center'][0]} != 85"
    assert _is_close(gbox["center"][1], 70), f"group center_y: {gbox['center'][1]} != 70"
    assert _is_close(gbox["extent"][0], 75), f"group extent_x: {gbox['extent'][0]} != 75"
    assert _is_close(gbox["extent"][1], 50), f"group extent_y: {gbox['extent'][1]} != 50"

    cbox = canvas.get_bounding_box()
    assert _is_close(cbox["center"][0], 85), f"canvas center_x: {cbox['center'][0]} != 85"
    assert _is_close(cbox["center"][1], 70), f"canvas center_y: {cbox['center'][1]} != 70"
    assert _is_close(cbox["extent"][0], 75), f"canvas extent_x: {cbox['extent'][0]} != 75"
    assert _is_close(cbox["extent"][1], 50), f"canvas extent_y: {cbox['extent'][1]} != 50"

    ctx.set_scene(None)


def api_bounding_box_intersection(width=256, height=256):
    """Check that hit testing finds points inside the rectangle and rejects points outside it."""
    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(
            offscreen=True,
            width=width,
            height=height,
            backend=_backend,
        )
    )
    assert ret == 0

    fill = ngl.ColorPaint(color=(1.0, 0.5, 0.0, 1.0))
    rect = ngl.DrawRect2D(rect=(78, 78, 100, 100), fill=fill, label="target")
    canvas = ngl.Canvas2D(children=[rect], width=width, height=height)

    scene = ngl.Scene.from_params(canvas, width=width, height=height)
    ret = ctx.set_scene(scene)
    assert ret == 0

    ret = ctx.draw(0.0)
    assert ret == 0

    # Center of rect (128, 128) should intersect
    nodes = ctx.get_nodes_at_point((128, 128))
    assert len(nodes) > 0, "center of rect should intersect"

    # Inside the rect
    nodes = ctx.get_nodes_at_point((100, 100))
    assert len(nodes) > 0, "inside rect should intersect"

    # Outside the rect
    nodes = ctx.get_nodes_at_point((10, 10))
    assert len(nodes) == 0, "outside rect should not intersect"

    ctx.set_scene(None)


def api_bounding_box_intersection_after_scene_reset(width=64, height=64):
    """Check that hit testing returns no nodes after the scene is detached and released."""
    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(
            offscreen=True,
            width=width,
            height=height,
            backend=_backend,
        )
    )
    assert ret == 0

    fill = ngl.ColorPaint(color=(1.0, 0.5, 0.0, 1.0))
    rect = ngl.DrawRect2D(rect=(0, 0, width, height), fill=fill)
    canvas = ngl.Canvas2D(children=[rect], width=width, height=height)

    scene = ngl.Scene.from_params(canvas, width=width, height=height)
    assert ctx.set_scene(scene) == 0
    assert ctx.draw(0.0) == 0
    assert len(ctx.get_nodes_at_point((width // 2, height // 2))) == 1

    assert ctx.set_scene(None) == 0
    del scene, canvas, rect, fill
    assert len(ctx.get_nodes_at_point((width // 2, height // 2))) == 0

    del ctx


def api_bounding_box_rotation(width=256, height=256):
    """Check that a 90-degree rotation swaps rectangle bound dimensions while preserving the center."""
    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(
            offscreen=True,
            width=width,
            height=height,
            backend=_backend,
        )
    )
    assert ret == 0

    # 200x100 rect at origin, rotated 90° around its center (100, 50)
    fill = ngl.ColorPaint(color=(1.0, 0.0, 0.0, 1.0))
    rect = ngl.DrawRect2D(rect=(0, 0, 200, 100), fill=fill, label="rect")
    group = ngl.Group2D(children=[rect], rotation=90.0, anchor=(100, 50))
    canvas = ngl.Canvas2D(children=[group], width=width, height=height)

    scene = ngl.Scene.from_params(canvas, width=width, height=height)
    ret = ctx.set_scene(scene)
    assert ret == 0

    ret = ctx.draw(0.0)
    assert ret == 0

    # After 90° rotation of a 200x100 rect around its center (100, 50):
    # The AABB should swap width/height: center stays (100, 50), extent becomes (50, 100)
    box = rect.get_bounding_box()
    assert _is_close(box["center"][0], 100), f"center_x: {box['center'][0]} != 100"
    assert _is_close(box["center"][1], 50), f"center_y: {box['center'][1]} != 50"
    assert _is_close(box["extent"][0], 50), f"extent_x: {box['extent'][0]} != 50"
    assert _is_close(box["extent"][1], 100), f"extent_y: {box['extent'][1]} != 100"

    # Group2D and Canvas should have the same AABB
    gbox = group.get_bounding_box()
    assert _is_close(gbox["center"][0], 100), f"group center_x: {gbox['center'][0]} != 100"
    assert _is_close(gbox["extent"][0], 50), f"group extent_x: {gbox['extent'][0]} != 50"
    assert _is_close(gbox["extent"][1], 100), f"group extent_y: {gbox['extent'][1]} != 100"

    ctx.set_scene(None)


def api_bounding_box_intersection_rotated(width=256, height=256):
    """Check that hit testing rejects points inside the bounding box but outside the rotated square.

    Rotate a DrawRect2D by 45 degrees to form a diamond.
    """
    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(
            offscreen=True,
            width=width,
            height=height,
            backend=_backend,
        )
    )
    assert ret == 0

    # 100x100 square centered at (128, 128), rotated 45° → diamond shape
    fill = ngl.ColorPaint(color=(1.0, 0.5, 0.0, 1.0))
    rect = ngl.DrawRect2D(rect=(78, 78, 100, 100), fill=fill, label="diamond")
    group = ngl.Group2D(children=[rect], rotation=45.0, anchor=(128, 128))
    canvas = ngl.Canvas2D(children=[group], width=width, height=height)

    scene = ngl.Scene.from_params(canvas, width=width, height=height)
    ret = ctx.set_scene(scene)
    assert ret == 0

    ret = ctx.draw(0.0)
    assert ret == 0

    # Center of diamond should hit
    nodes = ctx.get_nodes_at_point((128, 128))
    assert len(nodes) > 0, "center should intersect"

    # Point along the diagonal (still inside the rotated square)
    nodes = ctx.get_nodes_at_point((128, 80))
    assert len(nodes) > 0, "along diamond axis should intersect"

    # Inside the AABB but outside the rotated square
    nodes = ctx.get_nodes_at_point((60, 80))
    assert len(nodes) == 0, "inside AABB but outside rotated square should not intersect"

    # Outside everything
    nodes = ctx.get_nodes_at_point((10, 10))
    assert len(nodes) == 0, "far outside should not intersect"

    ctx.set_scene(None)


def _decompose_transform(matrix):
    """Decompose a column-major 4x4 matrix into 2D position, rotation and scale.

    Assume the matrix contains only translation, rotation and scale (TRS).
    """
    # Column-major: m[0],m[1] = first column, m[4],m[5] = second column, m[12],m[13] = translation
    sx = math.sqrt(matrix[0] ** 2 + matrix[1] ** 2)
    sy = math.sqrt(matrix[4] ** 2 + matrix[5] ** 2)
    rotation = math.degrees(math.atan2(matrix[1], matrix[0]))
    position = (matrix[12], matrix[13])
    return position, rotation, (sx, sy)


def api_transform_matrix(width=256, height=256):
    """Check that global matrices combine translation, rotation and scale and propagate to the child."""
    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(
            offscreen=True,
            width=width,
            height=height,
            backend=_backend,
        )
    )
    assert ret == 0

    fill = ngl.ColorPaint(color=(1.0, 0.0, 0.0, 1.0))
    rect = ngl.DrawRect2D(rect=(0, 0, 100, 80), fill=fill, label="rect")
    group = ngl.Group2D(
        children=[rect],
        translate=(50, 30),
        rotation=45.0,
        scale=(2.0, 0.5),
        anchor=(0, 0),
        label="group",
    )
    canvas = ngl.Canvas2D(children=[group], width=width, height=height)

    scene = ngl.Scene.from_params(canvas, width=width, height=height)
    ret = ctx.set_scene(scene)
    assert ret == 0

    ret = ctx.draw(0.0)
    assert ret == 0

    # Canvas transform should be identity
    m = canvas.get_global_transform_matrix()
    assert _is_close(m[0], 1) and _is_close(m[5], 1), f"canvas should be identity: {m}"

    # Group2D: translate=(50,30), rotation=45°, scale=(2.0, 0.5), anchor=(0,0)
    m = group.get_global_transform_matrix()
    position, rotation, scale = _decompose_transform(m)
    assert _is_close(position[0], 50), f"group position_x: {position[0]} != 50"
    assert _is_close(position[1], 30), f"group position_y: {position[1]} != 30"
    assert _is_close(rotation, 45), f"group rotation: {rotation} != 45"
    assert _is_close(scale[0] * 10, 20), f"group scale_x: {scale[0]} != 2.0"
    assert _is_close(scale[1] * 10, 5), f"group scale_y: {scale[1]} != 0.5"

    # DrawRect2D: same accumulated transform as Group2D (DrawRect2D has no own TRS)
    m_rect = rect.get_global_transform_matrix()
    position_r, rotation_r, scale_r = _decompose_transform(m_rect)
    assert _is_close(position_r[0], 50), f"rect position_x: {position_r[0]} != 50"
    assert _is_close(rotation_r, 45), f"rect rotation: {rotation_r} != 45"
    assert _is_close(scale_r[0] * 10, 20), f"rect scale_x: {scale_r[0]} != 2.0"

    ctx.set_scene(None)


def api_transform_matrix_nested(width=256, height=256):
    """Check that nested group translations accumulate in the child global transform."""
    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(
            offscreen=True,
            width=width,
            height=height,
            backend=_backend,
        )
    )
    assert ret == 0

    fill = ngl.ColorPaint(color=(1.0, 0.0, 0.0, 1.0))
    rect = ngl.DrawRect2D(rect=(0, 0, 50, 50), fill=fill, label="rect")

    # Inner group: translate by (10, 20)
    inner = ngl.Group2D(children=[rect], translate=(10, 20), label="inner")
    # Outer group: translate by (100, 50)
    outer = ngl.Group2D(children=[inner], translate=(100, 50), label="outer")
    canvas = ngl.Canvas2D(children=[outer], width=width, height=height)

    scene = ngl.Scene.from_params(canvas, width=width, height=height)
    ret = ctx.set_scene(scene)
    assert ret == 0

    ret = ctx.draw(0.0)
    assert ret == 0

    # Outer group: position should be (100, 50)
    m = outer.get_global_transform_matrix()
    position, _, _ = _decompose_transform(m)
    assert _is_close(position[0], 100), f"outer position_x: {position[0]} != 100"
    assert _is_close(position[1], 50), f"outer position_y: {position[1]} != 50"

    # Inner group: accumulated position should be (110, 70)
    m = inner.get_global_transform_matrix()
    position, _, _ = _decompose_transform(m)
    assert _is_close(position[0], 110), f"inner position_x: {position[0]} != 110"
    assert _is_close(position[1], 70), f"inner position_y: {position[1]} != 70"

    # DrawRect2D: same accumulated transform as inner group
    m = rect.get_global_transform_matrix()
    position, _, _ = _decompose_transform(m)
    assert _is_close(position[0], 110), f"rect position_x: {position[0]} != 110"
    assert _is_close(position[1], 70), f"rect position_y: {position[1]} != 70"

    ctx.set_scene(None)


def api_param_get(width=256, height=256):
    """Check that generated getters return defaults, configured parameters and subsequently edited values.

    These getters exercise the ngl_node_param_get_* API.
    """
    fill = ngl.ColorPaint(color=(0.8, 0.2, 0.1, 1.0))
    rect = ngl.DrawRect2D(rect=(10, 20, 100, 80), fill=fill)

    # vec4 getter
    assert rect.get_rect() == (10.0, 20.0, 100.0, 80.0)

    # f32 getter (default value)
    assert rect.get_rotation() == 0.0

    # Group2D with explicit values
    group = ngl.Group2D(children=[rect], rotation=45.0, opacity=0.5)
    assert group.get_rotation() == 45.0
    assert group.get_opacity() == 0.5

    # vec2 getter
    group2 = ngl.Group2D(children=[rect], translate=(100, 200), scale=(2.0, 0.5))
    assert group2.get_translate() == (100.0, 200.0)
    assert group2.get_scale() == (2.0, 0.5)

    # i32 getter
    canvas = ngl.Canvas2D(children=[rect], width=320, height=240)
    assert canvas.get_width() == 320
    assert canvas.get_height() == 240

    # str getter (label is a base node param)
    labeled = ngl.DrawRect2D(rect=(0, 0, 10, 10), fill=fill, label="my-rect")
    assert labeled.get_label() == "my-rect"

    # Live-changed value round-trips
    group.set_rotation(90.0)
    assert group.get_rotation() == 90.0


def api_transform_matrix_rotation_stability(width=256, height=256):
    """Check that global rotation matches angles sampled across a full turn, including the wrap boundary."""
    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(
            offscreen=True,
            width=width,
            height=height,
            backend=_backend,
        )
    )
    assert ret == 0

    fill = ngl.ColorPaint(color=(1.0, 0.0, 0.0, 1.0))
    rect = ngl.DrawRect2D(rect=(0, 0, 100, 80), fill=fill, label="rect")
    group = ngl.Group2D(children=[rect], anchor=(0, 0), label="group")
    canvas = ngl.Canvas2D(children=[group], width=width, height=height)

    scene = ngl.Scene.from_params(canvas, width=width, height=height)
    ret = ctx.set_scene(scene)
    assert ret == 0

    for angle in range(-180, 181, 15):
        group.set_rotation(float(angle))
        ret = ctx.draw(0.0)
        assert ret == 0

        rotation = group.get_global_rotation()
        # Compare using angular difference (handles ±180° wrap)
        diff = (rotation - angle + 180) % 360 - 180
        assert abs(diff) < 0.1, f"angle={angle}: got rotation={rotation:.2f} (diff={diff:.2f})"


def api_global_transform_getters(width=256, height=256):
    """Check that global position, rotation and scale propagate from the group to its child."""
    ctx = ngl.Context()
    ret = ctx.configure(
        ngl.Config(
            offscreen=True,
            width=width,
            height=height,
            backend=_backend,
        )
    )
    assert ret == 0

    fill = ngl.ColorPaint(color=(1.0, 0.0, 0.0, 1.0))
    rect = ngl.DrawRect2D(rect=(0, 0, 100, 80), fill=fill, label="rect")
    group = ngl.Group2D(
        children=[rect],
        translate=(50, 30),
        rotation=30.0,
        scale=(2.0, 0.5),
        anchor=(0, 0),
        label="group",
    )
    canvas = ngl.Canvas2D(children=[group], width=width, height=height)

    scene = ngl.Scene.from_params(canvas, width=width, height=height)
    ret = ctx.set_scene(scene)
    assert ret == 0

    ret = ctx.draw(0.0)
    assert ret == 0

    # Canvas2D: identity transform
    pos = canvas.get_global_position()
    rot = canvas.get_global_rotation()
    scl = canvas.get_global_scale()
    assert _is_close(pos[0], 0) and _is_close(pos[1], 0), f"canvas position: {pos}"
    assert _is_close(rot, 0), f"canvas rotation: {rot}"
    assert _is_close(scl[0], 1) and _is_close(scl[1], 1), f"canvas scale: {scl}"

    # Group2D: translate=(50,30), rotation=30, scale=(2.0, 0.5)
    pos = group.get_global_position()
    rot = group.get_global_rotation()
    scl = group.get_global_scale()
    assert _is_close(pos[0], 50), f"group position_x: {pos[0]} != 50"
    assert _is_close(pos[1], 30), f"group position_y: {pos[1]} != 30"
    assert _is_close(rot, 30), f"group rotation: {rot} != 30"
    assert _is_close(scl[0] * 10, 20), f"group scale_x: {scl[0]} != 2.0"
    assert _is_close(scl[1] * 10, 5), f"group scale_y: {scl[1]} != 0.5"

    # DrawRect2D: inherits group transform (no own TRS)
    pos = rect.get_global_position()
    rot = rect.get_global_rotation()
    scl = rect.get_global_scale()
    assert _is_close(pos[0], 50), f"rect position_x: {pos[0]} != 50"
    assert _is_close(pos[1], 30), f"rect position_y: {pos[1]} != 30"
    assert _is_close(rot, 30), f"rect rotation: {rot} != 30"
    assert _is_close(scl[0] * 10, 20), f"rect scale_x: {scl[0]} != 2.0"

    ctx.set_scene(None)
