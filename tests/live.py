#
# Copyright 2024-2026 Matthieu Bouron <matthieu.bouron@gmail.com>
# Copyright 2020-2022 GoPro Inc.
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
from pathlib import Path

import pynopegl as ngl
from pynopegl_utils.misc import load_media
from pynopegl_utils.tests.cmp_render import test_render
from pynopegl_utils.tests.cuepoints_utils import get_points_nodes
from pynopegl_utils.tests.data import (
    LAYOUTS,
    gen_floats,
    gen_ints,
    get_field_scene,
    match_fields,
)
from pynopegl_utils.toolbox.colors import COLORS

_SHARED_UNIFORM_CUEPOINTS = {"0": (-0.5, -0.5), "1": (0.5, 0.5)}


def _get_group_reorder_function():
    origin = (-1, -1)
    colors = [
        COLORS.white,
        COLORS.orange,
        COLORS.sgreen,
        COLORS.rose,
    ]
    offset = 2.0 / len(colors)
    draws = []
    for i, color in enumerate(colors):
        coord = (
            origin[0] + (i + 0.5) * offset,
            origin[1] + (i + 0.5) * offset,
            0.0,
        )
        quad = ngl.Quad()
        draw = ngl.DrawColor(color, geometry=quad)
        draw = ngl.Translate(draw, vector=coord)
        draws += [draw]
    group = ngl.Group(children=draws)

    def _reoder_group(t_id: int):
        if t_id == 1:
            group.swap_children(0, 3)
            group.swap_children(1, 2)
        elif t_id == 2:
            group.swap_children(0, 3)
            group.swap_children(1, 2)

    @test_render(
        width=128,
        height=128,
        tolerance=1,
        exercise_serialization=False,
        keyframes_callback=_reoder_group,
        keyframes=[0.0, 1.0, 2.0],
    )
    @ngl.scene()
    def live_group_reorder_func(cfg: ngl.SceneCfg):
        """Check that reversing and restoring child order changes which overlapping quads appear on top."""
        return group

    return live_group_reorder_func


live_group_reorder = _get_group_reorder_function()


def _get_group_add_remove_function():
    group = ngl.Group()
    red_draw = ngl.DrawColor(COLORS.red, geometry=ngl.Quad())
    green_draw = ngl.DrawColor(COLORS.green, geometry=ngl.Quad())

    def _add_remove_children(t_id: int):
        if t_id == 0:
            pass
        elif t_id == 1:
            group.add_children(red_draw)
        elif t_id == 2:
            group.add_children(green_draw)
        elif t_id == 3:
            group.remove_children(green_draw)

    @test_render(
        width=128,
        height=128,
        tolerance=1,
        exercise_serialization=False,
        keyframes_callback=_add_remove_children,
        keyframes=[0.0, 1.0, 2.0, 3.0],
    )
    @ngl.scene()
    def live_group_add_remove_func(cfg: ngl.SceneCfg):
        """Check that live child edits change an empty scene to red, then green, then red again."""
        return group

    return live_group_add_remove_func


live_group_add_remove = _get_group_add_remove_function()


def _get_group_reparent_function(width=128, height=128):
    content = ngl.Group2D(
        children=[
            ngl.DrawRect2D(rect=(16, 16, 96, 96), fill=ngl.ColorPaint(color=COLORS.orange + (1.0,))),
        ]
    )
    root = ngl.Canvas2D(children=[content], width=width, height=height)

    texture = ngl.Texture2D(width=width, height=height)
    offscreen = ngl.OffscreenCanvas2D(color_textures=[texture], width=width, height=height)
    fx = ngl.DrawRect2D(
        rect=(0, 0, width, height),
        fill=ngl.CustomPaint(
            glsl="""
            vec4 main(const ngl_FragmentInput frag) {
                vec4 c = src_sample(frag);
                return vec4(1.0 - c.rgb, c.a);
            }
        """,
            resources={"src": texture},
        ),
    )

    def _toggle(t_id: int):
        if t_id == 1:
            # Wrap: the offscreen chain joins the graph, then content moves into it
            root.add_children(offscreen, fx)
            root.reparent_child(offscreen, content)
        elif t_id == 2:
            # Unwrap: content comes back out before the chain leaves
            offscreen.reparent_child(root, content)
            root.remove_children(offscreen, fx)
        elif t_id == 3:
            # Wrap again, to catch state that only degrades on repetition
            root.add_children(offscreen, fx)
            root.reparent_child(offscreen, content)

    @test_render(
        width=width,
        height=height,
        tolerance=1,
        exercise_serialization=False,
        keyframes_callback=_toggle,
        keyframes=[0.0, 1.0, 2.0, 3.0],
    )
    @ngl.scene(width=width, height=height)
    def live_group_reparent_func(cfg: ngl.SceneCfg):
        """Check that repeatedly moving content into and out of an offscreen canvas toggles color inversion."""
        return root

    return live_group_reparent_func


live_group_reparent = _get_group_reparent_function()


def _get_offscreencanvas2d_resize_function(width=128, height=128):
    texture = ngl.Texture2D(width=width, height=height)
    canvas = ngl.OffscreenCanvas2D(
        children=[
            ngl.DrawRect2D(rect=(16, 16, 96, 96), fill=ngl.ColorPaint(color=COLORS.orange + (1.0,))),
        ],
        color_textures=[texture],
        width=width,
        height=height,
    )
    rect = ngl.DrawRect2D(rect=(0, 0, width, height), fill=ngl.TexturePaint(texture=texture))
    root = ngl.Canvas2D(children=[canvas, rect], width=width, height=height)

    def _resize(t_id: int):
        if t_id == 1:
            canvas.set_width(width * 2)
            canvas.set_height(height * 2)
        elif t_id == 2:
            canvas.set_width(width // 2)
            canvas.set_height(height // 2)
        elif t_id == 3:
            canvas.set_width(0)
            canvas.set_height(0)

    @test_render(
        width=width,
        height=height,
        tolerance=2,  # Two filtered passes can differ by two UNORM steps at an edge.
        exercise_serialization=False,
        keyframes_callback=_resize,
        keyframes=[0.0, 1.0, 2.0, 3.0],
    )
    @ngl.scene(width=width, height=height)
    def live_offscreencanvas2d_resize_func(cfg: ngl.SceneCfg):
        """Check that live canvas dimensions change the sampled rectangle size and zero restores the target size."""
        return root

    return live_offscreencanvas2d_resize_func


live_offscreencanvas2d_resize = _get_offscreencanvas2d_resize_function()


def _get_effect2d_reparent_function(width=128, height=128):
    content = ngl.Group2D(
        children=[ngl.DrawRect2D(rect=(16, 16, 96, 96), fill=ngl.ColorPaint(color=COLORS.orange + (1.0,)))]
    )
    root = ngl.Canvas2D(children=[content], width=width, height=height)

    fx = ngl.Effect2D(
        shaders=[
            ngl.Effect2DShader(
                glsl=textwrap.dedent("""
            vec4 main(const ngl_FragmentInput frag) {
                vec4 c = ngl_texture_sample(frag);
                return vec4(1.0 - c.rgb, c.a);
            }
        """),
            )
        ],
    )

    def _toggle(t_id: int):
        if t_id == 1:
            # Wrap: the effect joins the graph, then content moves into it
            root.add_children(fx)
            root.reparent_child(fx, content)
        elif t_id == 2:
            # Unwrap: content comes back out before the effect leaves
            fx.reparent_child(root, content)
            root.remove_children(fx)
        elif t_id == 3:
            # Wrap again, to catch state that only degrades on repetition
            root.add_children(fx)
            root.reparent_child(fx, content)

    @test_render(
        width=width,
        height=height,
        tolerance=1,
        exercise_serialization=False,
        keyframes_callback=_toggle,
        keyframes=[0.0, 1.0, 2.0, 3.0],
    )
    @ngl.scene(width=width, height=height)
    def live_effect2d_reparent_func(cfg: ngl.SceneCfg):
        """Check that repeatedly moving content into and out of an effect toggles color inversion."""
        return root

    return live_effect2d_reparent_func


live_effect2d_reparent = _get_effect2d_reparent_function()


def _get_live_shared_uniform_scene(cfg: ngl.SceneCfg, color, debug_positions):
    group = ngl.Group()
    for i in range(2):
        quad = ngl.Quad((-1 + i, -1 + i, 0), (1, 0, 0), (0, 1, 0))
        draw = ngl.DrawColor(color, geometry=quad)
        group.add_children(draw)
    if debug_positions:
        group.add_children(get_points_nodes(cfg, _SHARED_UNIFORM_CUEPOINTS))
    return group


def _get_live_shared_uniform_with_block_scene(cfg: ngl.SceneCfg, color, layout, debug_positions):
    vertex = textwrap.dedent("""\
    void main()
    {
        ngl_out_pos = ngl_projection_matrix * ngl_modelview_matrix * vec4(ngl_position, 1.0);
    }
    """)
    fragment = textwrap.dedent("""\
    void main()
    {
        ngl_out_color = vec4(data.color, 1.0);
    }
    """)
    program = ngl.Program(vertex=vertex, fragment=fragment)
    group = ngl.Group()
    for i in range(2):
        block = ngl.Block(fields=[color], layout=layout)
        quad = ngl.Quad((-1 + i, -1 + i, 0), (1, 0, 0), (0, 1, 0))
        draw = ngl.Draw(quad, program)
        draw.update_frag_resources(data=block)
        group.add_children(draw)
    if debug_positions:
        group.add_children(get_points_nodes(cfg, _SHARED_UNIFORM_CUEPOINTS))
    return group


def _get_live_shared_uniform_function(layout=None):
    data = [COLORS.red, COLORS.blue]
    color = ngl.UniformVec3(value=COLORS.black, label="color")

    def keyframes_callback(t_id):
        color.set_value(*data[t_id])

    @test_render(
        width=128,
        height=128,
        keyframes=len(data),
        keyframes_callback=keyframes_callback,
        tolerance=1,
        exercise_serialization=False,
        debug_positions=False,
    )
    @ngl.scene(controls=dict(debug_positions=ngl.scene.Bool()))
    def scene_func(cfg: ngl.SceneCfg, debug_positions=True):
        """Check that editing a shared color updates both quads, including when separate blocks reference it."""
        cfg.duration = 0
        if layout:
            return _get_live_shared_uniform_with_block_scene(cfg, color, layout, debug_positions)
        else:
            return _get_live_shared_uniform_scene(cfg, color, debug_positions)

    return scene_func


live_shared_uniform = _get_live_shared_uniform_function(None)
live_shared_uniform_std140 = _get_live_shared_uniform_function("std140")
live_shared_uniform_std430 = _get_live_shared_uniform_function("std430")


def _get_media_change_function():
    media0 = ngl.Media(filename=load_media("mire").filename)
    media1 = ngl.Media(filename=load_media("rooster").filename)

    def _change_media(t_id: int):
        if t_id == 1:
            media0.set_filename(load_media("cat").filename)
            media1.set_filename(load_media("panda").filename)

    @test_render(
        width=128,
        height=128,
        tolerance=5,
        exercise_serialization=False,
        keyframes_callback=_change_media,
        keyframes=[0.0, 0.0, 12.0],
    )
    @ngl.scene()
    def live_media_change_func(cfg: ngl.SceneCfg):
        """Check that replacing media filenames updates both the active video and a video shown later."""
        # Build a scene with 2 successive media displayed, 10 seconds each
        return ngl.Group(
            children=[
                ngl.TimeRangeFilter(child=ngl.DrawTexture(ngl.Texture2D(data_src=media0)), start=0, end=10),
                ngl.TimeRangeFilter(child=ngl.DrawTexture(ngl.Texture2D(data_src=media1)), start=10, end=20),
            ]
        )

    return live_media_change_func


live_media_change = _get_media_change_function()


def _get_timerangefilter_update_function():
    draw = ngl.DrawColor(color=COLORS.orange)
    range = ngl.TimeRangeFilter(draw, start=5.0, end=10.0)

    def _update_timerange(t_id: int):
        if t_id == 0:
            pass
        elif t_id == 1:
            range.set_range(0.0, 5.0)
        elif t_id == 2:
            range.set_start(0.0)
            range.set_end(15.0)
        elif t_id == 3:
            range.set_range(10.0, 15.0)

    @test_render(
        width=128,
        height=128,
        tolerance=1,
        exercise_serialization=False,
        keyframes_callback=_update_timerange,
        keyframes=[0.0, 0.0, 10.0, 15.0],
    )
    @ngl.scene()
    def live_timerangefilter_update_func(cfg: ngl.SceneCfg):
        """Check that live range edits immediately change visibility and keep the end boundary exclusive."""
        return range

    return live_timerangefilter_update_func


live_timerangefilter_update = _get_timerangefilter_update_function()


def _get_live_spec():
    livechange_b = [[True], [False]]
    livechange_f = [[v] for v in gen_floats(4)[1:3]]
    livechange_v2 = gen_floats(2), gen_floats(2)[::-1]
    livechange_v3 = gen_floats(3), gen_floats(3)[::-1]
    livechange_v4 = gen_floats(4), gen_floats(4)[::-1]
    livechange_i = [[v] for v in gen_ints(4)[1:3]]
    livechange_mat4 = gen_floats(4 * 4), gen_floats(4 * 4)[::-1]
    livechange_quat = livechange_v4

    # fmt: off
    spec = [
        dict(name="b",  type="bool",      category="single", livechange=livechange_b),
        dict(name="f",  type="float",     category="single", livechange=livechange_f),
        dict(name="v2", type="vec2",      category="single", livechange=livechange_v2),
        dict(name="v3", type="vec3",      category="single", livechange=livechange_v3),
        dict(name="v4", type="vec4",      category="single", livechange=livechange_v4),
        dict(name="i",  type="int",       category="single", livechange=livechange_i),
        dict(name="m4", type="mat4",      category="single", livechange=livechange_mat4),
        dict(name="qm", type="quat_mat4", category="single", livechange=livechange_quat),
        dict(name="qv", type="quat_vec4", category="single", livechange=livechange_quat),
    ]
    # fmt: on

    spec.append(
        dict(
            name="c",
            type="color",
            func=lambda data: ngl.UniformColor(data, space="hsl"),
            category="single",
            livechange=livechange_v3,
        ),
    )

    return spec


def _get_live_trf_spec():
    t0 = ngl.Identity()
    t1 = ngl.Transform(t0)
    t2 = ngl.Translate(t1)
    t3 = ngl.Rotate(t2)
    t4 = ngl.Scale(t3)
    t5 = ngl.RotateQuat(t4)
    t6 = ngl.Skew(t5)

    return [
        dict(
            name="m4",
            type="mat4",
            category="single",
            func=lambda data: ngl.UniformMat4(data, transform=t6),
            livechange=(
                # fmt: off
                lambda: t1.set_matrix(                      # trf_step=1
                    0.1, 0.2, 0.0, 0.0,
                    0.0, 0.3, 0.4, 0.0,
                    0.0, 0.0, 0.5, 0.0,
                    0.8, 0.7, 0.0, 0.6,
                ),
                lambda: t2.set_vector(0.2, 0.7, -0.4),      # trf_step=2
                lambda: t3.set_angle(123.4),                # trf_step=3
                lambda: t4.set_factors(0.7, 1.4, 0.2),      # trf_step=4
                lambda: t5.set_quat(0, 0, -0.474, 0.880),   # trf_step=5
                lambda: t6.set_angles(0, 50, -145),         # trf_step=6
                lambda: t6.set_angles(0, 0, 0),
                lambda: t5.set_quat(0, 0, 0, 1),
                lambda: t4.set_factors(1, 1, 1),
                lambda: t3.set_angle(0),
                lambda: t2.set_vector(0, 0, 0),
                lambda: t1.set_matrix(
                    1.0, 0.0, 0.0, 0.0,
                    0.0, 1.0, 0.0, 0.0,
                    0.0, 0.0, 1.0, 0.0,
                    0.0, 0.0, 0.0, 1.0,
                )
                # fmt: on
            ),
        ),
    ]


def _get_live_function(spec, category, field_type, layout):
    fields = match_fields(spec, category, field_type)
    assert len(fields) == 1
    field = fields[0]
    data_src = field["livechange"]

    def keyframes_callback(t_id):
        if t_id:
            v = data_src[t_id - 1]
            field["node"].set_value(*v)

    @test_render(
        width=128,
        height=128,
        keyframes=len(data_src) + 1,
        keyframes_callback=keyframes_callback,
        tolerance=1,
        exercise_serialization=False,
        debug_positions=False,
    )
    @ngl.scene(
        controls=dict(
            seed=ngl.scene.Range(range=[0, 100]),
            debug_positions=ngl.scene.Bool(),
            color_tint=ngl.scene.Bool(),
        )
    )
    def scene_func(cfg: ngl.SceneCfg, seed=0, debug_positions=True, color_tint=False):
        """Check that live value edits reach shader fields with the selected type and layout."""
        cfg.duration = 0
        return get_field_scene(cfg, spec, category, field_type, seed, debug_positions, layout, color_tint)

    return scene_func


def _get_live_trf_function(spec, category, field_type, layout):
    fields = match_fields(spec, category, field_type)
    assert len(fields) == 1
    field = fields[0]
    livechange_funcs = field["livechange"]

    def keyframes_callback(t_id):
        livechange_funcs[t_id]()

    @test_render(
        width=128,
        height=128,
        keyframes=len(livechange_funcs),
        keyframes_callback=keyframes_callback,
        tolerance=1,
        exercise_serialization=False,
        debug_positions=False,
    )
    @ngl.scene(
        controls=dict(
            seed=ngl.scene.Range(range=[0, 100]),
            debug_positions=ngl.scene.Bool(),
            color_tint=ngl.scene.Bool(),
            trf_step=ngl.scene.Range(range=[0, len(livechange_funcs)]),
        )
    )
    def scene_func(cfg: ngl.SceneCfg, seed=0, debug_positions=True, color_tint=False, trf_step=0):
        """Check that editing and resetting a transform chain updates the matrix read by the shader."""
        cfg.duration = 0
        s = get_field_scene(cfg, spec, category, field_type, seed, debug_positions, layout, color_tint)
        for i in range(trf_step):
            keyframes_callback(i)
        return s

    return scene_func


def _get_text_change_function():
    _font = Path(__file__).resolve().parent / "assets" / "fonts" / "Quicksand-Medium.ttf"
    text_node = ngl.Text(
        text="Hello",
        font_faces=[ngl.FontFace(_font.as_posix())],
    )

    def _change_text(t_id: int):
        if t_id == 1:
            text_node.set_text("Hello World")  # adds W, o, r, l, d, space
        elif t_id == 2:
            text_node.set_text("World")  # reuses existing glyphs
        elif t_id == 3:
            text_node.set_text("Hello World!")  # adds !
        elif t_id == 4:
            text_node.set_text("Greetings")  # adds G, t, i, n, g, s
        elif t_id == 5:
            text_node.set_text("Hello World! Greetings")  # all reused

    @test_render(
        width=320,
        height=180,
        tolerance=1,
        exercise_serialization=False,
        keyframes_callback=_change_text,
        keyframes=[0.0, 0.0, 0.0, 0.0, 0.0, 0.0],
    )
    @ngl.scene()
    def live_text_change_func(cfg: ngl.SceneCfg):
        """Check that live text changes render both new glyphs and glyphs reused from earlier strings."""
        cfg.width, cfg.height = 1280, 720
        return text_node

    return live_text_change_func


live_text_change = _get_text_change_function()


def _bootstrap():
    for layout in LAYOUTS:
        spec = _get_live_spec()
        for field_info in spec:
            category, field_type = field_info["category"], field_info["type"]
            func_name = f"live_{category}_{field_type}_{layout}"
            globals()[func_name] = _get_live_function(spec, category, field_type, layout)

        spec = _get_live_trf_spec()
        for field_info in spec:
            category, field_type = field_info["category"], field_info["type"]
            func_name = f"live_trf_{category}_{field_type}_{layout}"
            globals()[func_name] = _get_live_trf_function(spec, category, field_type, layout)


_bootstrap()
