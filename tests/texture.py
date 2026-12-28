#
# Copyright 2023-2026 Matthieu Bouron <matthieu.bouron@gmail.com>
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

import array
from textwrap import dedent

import pynopegl as ngl
from pynopegl_utils.misc import get_shader, load_media
from pynopegl_utils.tests.cmp_render import test_render
from pynopegl_utils.toolbox.colors import COLORS, get_random_color_buffer


def _draw_buffer(cfg: ngl.SceneCfg, w, h):
    frag = dedent("""\
        void main()
        {
            float color = texture(tex0, var_tex0_coord).r;
            ngl_out_color = vec4(color, 0.0, 0.0, 1.0);
        }
        """)
    n = w * h
    data = array.array("B", [i * 255 // n for i in range(n)])
    buf = ngl.BufferUByte(data=data)
    texture = ngl.Texture2D(width=w, height=h, data_src=buf, min_filter="nearest", mag_filter="nearest")
    program = ngl.Program(vertex=get_shader("texture.vert"), fragment=frag)
    program.update_vert_out_vars(var_tex0_coord=ngl.IOVec2(), var_uvcoord=ngl.IOVec2())
    draw = ngl.Draw(ngl.Quad(), program)
    draw.update_frag_resources(tex0=texture)
    return draw


@test_render()
@ngl.scene(width=128, height=128, controls=dict(w=ngl.scene.Range(range=[1, 128]), h=ngl.scene.Range(range=[1, 128])))
def texture_data(cfg: ngl.SceneCfg, w=4, h=5):
    """Check that uploaded byte-buffer texels form a stepped red gradient."""
    return _draw_buffer(cfg, w, h)


@test_render()
@ngl.scene(width=128, height=128, controls=dict(dim=ngl.scene.Range(range=[1, 100])))
def texture_data_animated(cfg: ngl.SceneCfg, dim=8):
    """Check that the first animated buffer keyframe uploads as a grid of colored texels."""
    cfg.duration = 3.0
    nb_kf = int(cfg.duration)
    buffers = [get_random_color_buffer(cfg.rng, dim) for _ in range(nb_kf)]
    random_animkf = []
    time_scale = cfg.duration / float(nb_kf)
    for i, buf in enumerate(buffers + [buffers[0]]):
        random_animkf.append(ngl.AnimKeyFrameBuffer(i * time_scale, buf))
    random_buffer = ngl.AnimatedBufferVec4(keyframes=random_animkf)
    random_tex = ngl.Texture2D(
        data_src=random_buffer,
        width=dim,
        height=dim,
        min_filter="nearest",
        mag_filter="nearest",
    )
    return ngl.DrawTexture(random_tex)


@test_render()
@ngl.scene(width=128, height=128, controls=dict(h=ngl.scene.Range(range=[1, 32])))
def texture_data_unaligned_row(cfg: ngl.SceneCfg, h=32):
    """Check that uploading rows without four-byte alignment preserves the red gradient."""
    return _draw_buffer(cfg, 1, h)


@test_render(keyframes=(0, 1, 0))
@ngl.scene(width=128, height=128, controls=dict(w=ngl.scene.Range(range=[1, 128]), h=ngl.scene.Range(range=[1, 128])))
def texture_data_seek_timeranges(cfg: ngl.SceneCfg, w=4, h=5):
    """Check that the buffer texture reappears after seeking out of its active range and back."""
    cfg.duration = 1
    return ngl.TimeRangeFilter(_draw_buffer(cfg, w, h), end=1)


@test_render(keyframes=5, diff_threshold=0.01)
@ngl.scene(width=320, height=240)
def texture_displacement(cfg: ngl.SceneCfg):
    """Check that a rendered displacement texture applies an animated wave to the video."""
    m0 = load_media("mire")
    cfg.duration = m0.duration
    cfg.width, cfg.height = m0.width, m0.height
    m = ngl.Media(m0.filename)
    source_tex = ngl.Texture2D(data_src=m, min_filter="nearest", mag_filter="nearest")

    # Generate a displacement texture
    vert = dedent("""
        void main()
        {
            ngl_out_pos = ngl_projection_matrix * ngl_modelview_matrix * vec4(ngl_position, 1.0);
            uv = ngl_uvcoord;
        }
        """)
    frag = dedent("""
        void main()
        {
            float d = (sin(uv.y * 10.0 + t) + 1.0) / 2.0 * 0.1;
            ngl_out_color = vec4(0.0, d, 0.0, 0.0);
        }
        """)
    q = ngl.Quad((-1, -1, 0), (2, 0, 0), (0, 2, 0))
    p = ngl.Program(vertex=vert, fragment=frag)
    p.update_vert_out_vars(uv=ngl.IOVec2())
    displace_draw = ngl.Draw(q, p)
    displace_draw.update_frag_resources(t=ngl.Time())

    displace_tex = ngl.Texture2D(width=m0.width, height=m0.height, min_filter="nearest", mag_filter="nearest")
    rtt = ngl.RenderToTexture(displace_draw)
    rtt.add_color_textures(displace_tex)

    draw = ngl.DrawDisplace(source_tex, displace_tex)
    return ngl.Group(children=[rtt, draw])


_RENDER_TO_CUBEMAP_VERT = """
void main()
{
    ngl_out_pos = ngl_projection_matrix * ngl_modelview_matrix * vec4(ngl_position, 1.0);
}
"""


_RENDER_CUBEMAP_VERT = """
void main()
{
    ngl_out_pos = ngl_projection_matrix * ngl_modelview_matrix * vec4(ngl_position, 1.0);
    var_uvcoord = ngl_position;
}
"""


_RENDER_CUBEMAP_FRAG = """
void main()
{
    ngl_out_color = texture(tex0, vec3(var_uvcoord.xy, 0.5));
}
"""


def _get_texture_cubemap_from_mrt_scene(cfg: ngl.SceneCfg, samples=0):
    frag = dedent("""\
        void main()
        {
            ngl_out_color[0] = vec4(1.0, 0.0, 0.0, 1.0); // right
            ngl_out_color[1] = vec4(0.0, 1.0, 0.0, 1.0); // left
            ngl_out_color[2] = vec4(0.0, 0.0, 1.0, 1.0); // top
            ngl_out_color[3] = vec4(1.0, 1.0, 0.0, 1.0); // bottom
            ngl_out_color[4] = vec4(0.0, 1.0, 1.0, 1.0); // back
            ngl_out_color[5] = vec4(1.0, 0.0, 1.0, 1.0); // front
        }
        """)
    program = ngl.Program(vertex=_RENDER_TO_CUBEMAP_VERT, fragment=frag, nb_frag_output=6)
    program.update_vert_out_vars(var_uvcoord=ngl.IOVec3())
    quad = ngl.Quad((-1, -1, 0), (2, 0, 0), (0, 2, 0))
    draw = ngl.Draw(quad, program)
    cube = ngl.TextureCube(size=64, min_filter="linear", mag_filter="linear")
    rtt = ngl.RenderToTexture(draw, [cube], samples=samples)

    program = ngl.Program(vertex=_RENDER_CUBEMAP_VERT, fragment=_RENDER_CUBEMAP_FRAG)
    program.update_vert_out_vars(var_uvcoord=ngl.IOVec3())
    draw = ngl.Draw(quad, program)
    draw.update_frag_resources(tex0=cube)

    return ngl.Group(children=[rtt, draw])


def _get_texture_cubemap_from_mrt_scene_2_pass(cfg: ngl.SceneCfg, samples=0):
    group = ngl.Group()
    quad = ngl.Quad((-1, -1, 0), (2, 0, 0), (0, 2, 0))
    cube = ngl.TextureCube(size=64, min_filter="linear", mag_filter="linear")
    frag_x2 = dedent("""\
        void main()
        {
            ngl_out_color[0] = vec4(1.0, 0.0, 0.0, 1.0); // right
            ngl_out_color[1] = vec4(0.0, 1.0, 0.0, 1.0); // left
        }
        """)
    frag_x4 = dedent("""\
        void main()
        {
            ngl_out_color[0] = vec4(0.0, 0.0, 1.0, 1.0); // top
            ngl_out_color[1] = vec4(1.0, 1.0, 0.0, 1.0); // bottom
            ngl_out_color[2] = vec4(0.0, 1.0, 1.0, 1.0); // back
            ngl_out_color[3] = vec4(1.0, 0.0, 1.0, 1.0); // front
        }
        """)

    layer_base = 0
    for layer_count, fragment in ((2, frag_x2), (4, frag_x4)):
        program = ngl.Program(vertex=_RENDER_TO_CUBEMAP_VERT, fragment=fragment, nb_frag_output=layer_count)
        program.update_vert_out_vars(var_uvcoord=ngl.IOVec3())
        draw = ngl.Draw(quad, program)
        color_textures = [ngl.TextureView(cube, layer) for layer in range(layer_base, layer_base + layer_count)]
        rtt = ngl.RenderToTexture(draw, color_textures, samples=samples)
        group.add_children(rtt)
        layer_base += layer_count

    program = ngl.Program(vertex=_RENDER_CUBEMAP_VERT, fragment=_RENDER_CUBEMAP_FRAG)
    program.update_vert_out_vars(var_uvcoord=ngl.IOVec3())
    draw = ngl.Draw(quad, program)
    draw.update_frag_resources(tex0=cube)
    group.add_children(draw)

    return group


def _get_texture_cubemap(mipmap_filter="none"):
    n = 64
    p = n * n
    cb_data = array.array(
        "B",
        (255, 0, 0, 255) * p
        + (0, 255, 0, 255) * p
        + (0, 0, 255, 255) * p
        + (255, 255, 0, 255) * p
        + (0, 255, 255, 255) * p
        + (255, 0, 255, 255) * p,
    )
    cb_buffer = ngl.BufferUBVec4(data=cb_data)
    cube = ngl.TextureCube(
        size=n, min_filter="linear", mag_filter="linear", data_src=cb_buffer, mipmap_filter=mipmap_filter
    )
    return cube


@test_render(tolerance=3)
@ngl.scene(width=400, height=400)
def texture_cubemap(cfg: ngl.SceneCfg):
    """Check that cubemap sampling selects the expected solid color for each visible face."""
    cube = _get_texture_cubemap()
    program = ngl.Program(vertex=_RENDER_CUBEMAP_VERT, fragment=_RENDER_CUBEMAP_FRAG)
    program.update_vert_out_vars(var_uvcoord=ngl.IOVec3())
    quad = ngl.Quad((-1, -1, 0), (2, 0, 0), (0, 2, 0))
    draw = ngl.Draw(quad, program)
    draw.update_frag_resources(tex0=cube)
    return draw


@test_render(tolerance=3)
@ngl.scene(width=400, height=400)
def texture_cubemap_mipmap(cfg: ngl.SceneCfg):
    """Check that sampling mip level one preserves the cubemap face colors."""
    frag = dedent("""\
        void main()
        {
            ngl_out_color = textureLod(tex0, vec3(var_uvcoord.xy, 0.5), 1.0);
        }
        """)
    cube = _get_texture_cubemap(mipmap_filter="nearest")
    program = ngl.Program(vertex=_RENDER_CUBEMAP_VERT, fragment=frag)
    program.update_vert_out_vars(var_uvcoord=ngl.IOVec3())
    quad = ngl.Quad((-1, -1, 0), (2, 0, 0), (0, 2, 0))
    draw = ngl.Draw(quad, program)
    draw.update_frag_resources(tex0=cube)
    return draw


@test_render(tolerance=3)
@ngl.scene(width=400, height=400)
def texture_cubemap_from_mrt(cfg: ngl.SceneCfg):
    """Check that sampling a cubemap shows the face colors written by multiple render targets."""
    return _get_texture_cubemap_from_mrt_scene(cfg)


@test_render(tolerance=3)
@ngl.scene(width=400, height=400)
def texture_cubemap_from_mrt_msaa(cfg: ngl.SceneCfg):
    """Check that multisample rendering resolves the face colors into a sampled cubemap."""
    return _get_texture_cubemap_from_mrt_scene(cfg, 4)


@test_render(tolerance=3)
@ngl.scene(width=400, height=400)
def texture_cubemap_from_mrt_2_pass(cfg: ngl.SceneCfg):
    """Check that two render passes populate separate cubemap faces without overwriting each other."""
    return _get_texture_cubemap_from_mrt_scene_2_pass(cfg)


@test_render(tolerance=3)
@ngl.scene(width=400, height=400)
def texture_cubemap_from_mrt_2_pass_msaa(cfg: ngl.SceneCfg):
    """Check that two multisample passes preserve the colors written to separate cubemap faces."""
    return _get_texture_cubemap_from_mrt_scene_2_pass(cfg, 4)


@test_render(tolerance=1)
@ngl.scene(width=32, height=32)
def texture_clear_and_scissor(cfg: ngl.SceneCfg):
    """Check that an offscreen clear fills the texture despite an earlier empty scissor and color write mask."""
    draw = ngl.DrawColor(COLORS.white, color_write_mask="")
    scissor = ngl.Scissor(draw, rect=(0, 0, 0, 0))

    texture = ngl.Texture2D(width=64, height=64, min_filter="nearest", mag_filter="nearest")
    rtt = ngl.RenderToTexture(ngl.Identity(), [texture], clear_color=COLORS.orange + (1,))
    draw = ngl.DrawTexture(texture)

    return ngl.Group(children=[scissor, rtt, draw])


@test_render()
@ngl.scene(width=64, height=64)
def texture_scissor(cfg: ngl.SceneCfg):
    """Check that scissoring restricts orange drawing inside an otherwise black texture."""
    draw = ngl.DrawColor(COLORS.orange)
    scissor = ngl.Scissor(draw, rect=(0.5, 0.5, 0.5, 0.5))

    texture = ngl.Texture2D(width=64, height=64, min_filter="nearest", mag_filter="nearest")
    rtt = ngl.RenderToTexture(scissor, [texture], clear_color=(0, 0, 0, 1))
    draw = ngl.DrawTexture(texture)
    return ngl.Group(children=[rtt, draw])


_TEXTURE2D_ARRAY_VERT = """
void main()
{
    ngl_out_pos = ngl_projection_matrix * ngl_modelview_matrix * vec4(ngl_position, 1.0);
    var_tex0_coord = (tex0_coord_matrix * vec4(ngl_uvcoord, 0.0, 1.0)).xy;
}
"""


_TEXTURE2D_ARRAY_FRAG = """
void main()
{
    ngl_out_color = texture(tex0, vec3(var_tex0_coord, 0.0))
                  + texture(tex0, vec3(var_tex0_coord, 1.0))
                  + texture(tex0, vec3(var_tex0_coord, 2.0));
}
"""


def _get_texture_2d_array(cfg: ngl.SceneCfg, mipmap_filter="none"):
    width, height, depth = 9, 9, 3
    n = width * height
    data = array.array("B")
    for i in cfg.rng.sample(range(n), n):
        data.extend([i * 255 // n, 0, 0, 255])
    for i in cfg.rng.sample(range(n), n):
        data.extend([0, i * 255 // n, 0, 255])
    for i in cfg.rng.sample(range(n), n):
        data.extend([0, 0, i * 255 // n, 255])
    texture_buffer = ngl.BufferUBVec4(data=data)
    texture = ngl.Texture2DArray(
        width=width,
        height=height,
        depth=depth,
        data_src=texture_buffer,
        mipmap_filter=mipmap_filter,
        min_filter="nearest",
        mag_filter="nearest",
    )
    return texture


@test_render()
@ngl.scene(width=320, height=320)
def texture_2d_array(cfg: ngl.SceneCfg):
    """Check that sampling three array layers combines their separate red, green and blue patterns."""
    texture = _get_texture_2d_array(cfg)
    quad = ngl.Quad((-1, -1, 0), (2, 0, 0), (0, 2, 0))
    program = ngl.Program(vertex=_TEXTURE2D_ARRAY_VERT, fragment=_TEXTURE2D_ARRAY_FRAG)
    program.update_vert_out_vars(var_tex0_coord=ngl.IOVec2())
    draw = ngl.Draw(quad, program)
    draw.update_frag_resources(tex0=texture)
    return draw


@test_render(tolerance=4)
@ngl.scene(width=320, height=180)
def texture_2d_array_mipmap(cfg: ngl.SceneCfg):
    """Check that mip level two combines the downsampled patterns from all three array layers."""
    frag = dedent("""\
        void main()
        {
            ngl_out_color = textureLod(tex0, vec3(var_tex0_coord, 0.0), 2.0)
                          + textureLod(tex0, vec3(var_tex0_coord, 1.0), 2.0)
                          + textureLod(tex0, vec3(var_tex0_coord, 2.0), 2.0);
        }
        """)
    texture = _get_texture_2d_array(cfg, mipmap_filter="nearest")
    quad = ngl.Quad((-1, -1, 0), (2, 0, 0), (0, 2, 0))
    program = ngl.Program(vertex=_TEXTURE2D_ARRAY_VERT, fragment=frag)
    program.update_vert_out_vars(var_tex0_coord=ngl.IOVec2())
    draw = ngl.Draw(quad, program)
    draw.update_frag_resources(tex0=texture)
    return draw


_STEPS = 4


def _get_texture_2d_array_from_mrt_scene(cfg: ngl.SceneCfg, samples=0):
    vert = dedent("""\
        void main()
        {
            ngl_out_pos = ngl_projection_matrix * ngl_modelview_matrix * vec4(ngl_position, 1.0);
            var_uvcoord = ngl_uvcoord;
        }
        """)
    frag = dedent("""\
        void main()
        {
            float x = floor(var_uvcoord.x * steps) / steps;
            x = var_uvcoord.y < 0.5 ? x : 1.0 - x;
            ngl_out_color[0] = vec4(x, 0.0, 0.0, 1.0);
            ngl_out_color[1] = vec4(0.0, x, 0.0, 1.0);
            ngl_out_color[2] = vec4(0.0, 0.0, x, 1.0);
        }
        """)

    depth = 3
    program = ngl.Program(vertex=vert, fragment=frag, nb_frag_output=depth)
    program.update_vert_out_vars(var_uvcoord=ngl.IOVec2())
    quad = ngl.Quad((-1, -1, 0), (2, 0, 0), (0, 2, 0))
    draw = ngl.Draw(quad, program)
    draw.update_frag_resources(steps=ngl.UniformFloat(value=_STEPS))
    texture = ngl.Texture2DArray(width=64, height=64, depth=depth, min_filter="nearest", mag_filter="nearest")
    rtt = ngl.RenderToTexture(draw, [texture], samples=samples)

    program = ngl.Program(vertex=_TEXTURE2D_ARRAY_VERT, fragment=_TEXTURE2D_ARRAY_FRAG)
    program.update_vert_out_vars(var_tex0_coord=ngl.IOVec2())
    draw = ngl.Draw(quad, program)
    draw.update_frag_resources(tex0=texture)

    return ngl.Group(children=[rtt, draw])


@test_render(tolerance=1)
@ngl.scene(width=128, height=128)
def texture_2d_array_from_mrt(cfg: ngl.SceneCfg):
    """Check that separately rendered RGB array layers combine into stepped grayscale ramps."""
    return _get_texture_2d_array_from_mrt_scene(cfg)


@test_render(tolerance=1)
@ngl.scene(width=128, height=128)
def texture_2d_array_from_mrt_msaa(cfg: ngl.SceneCfg):
    """Check that multisample rendering resolves RGB array layers into stepped grayscale ramps."""
    return _get_texture_2d_array_from_mrt_scene(cfg, 4)


_TEXTURE3D_VERT = """
void main()
{
    ngl_out_pos = ngl_projection_matrix * ngl_modelview_matrix * vec4(ngl_position, 1.0);
    var_tex0_coord = (tex0_coord_matrix * vec4(ngl_uvcoord, 0.0, 1.0)).xy;
}
"""


_TEXTURE3D_FRAG = """
void main()
{
    ngl_out_color = texture(tex0, vec3(var_tex0_coord, 0.0))
                  + texture(tex0, vec3(var_tex0_coord, 0.5))
                  + texture(tex0, vec3(var_tex0_coord, 1.0));
}
"""


@test_render()
@ngl.scene(width=400, height=400)
def texture_3d(cfg: ngl.SceneCfg):
    """Check that sampling three depth slices combines their separate red, green and blue patterns."""
    width, height, depth = 9, 9, 3
    n = width * height
    data = array.array("B")
    for i in cfg.rng.sample(range(n), n):
        data.extend([i * 255 // n, 0, 0, 255])
    for i in cfg.rng.sample(range(n), n):
        data.extend([0, i * 255 // n, 0, 255])
    for i in cfg.rng.sample(range(n), n):
        data.extend([0, 0, i * 255 // n, 255])
    texture_buffer = ngl.BufferUBVec4(data=data)
    texture = ngl.Texture3D(
        width=width,
        height=height,
        depth=depth,
        data_src=texture_buffer,
        min_filter="nearest",
        mag_filter="nearest",
    )

    quad = ngl.Quad((-1, -1, 0), (2, 0, 0), (0, 2, 0))
    program = ngl.Program(vertex=_TEXTURE3D_VERT, fragment=_TEXTURE3D_FRAG)
    program.update_vert_out_vars(var_tex0_coord=ngl.IOVec2())
    draw = ngl.Draw(quad, program)
    draw.update_frag_resources(tex0=texture)
    return draw


def _get_texture_3d_from_mrt_scene(cfg: ngl.SceneCfg, samples=0):
    vert = dedent("""\
        void main()
        {
            ngl_out_pos = ngl_projection_matrix * ngl_modelview_matrix * vec4(ngl_position, 1.0);
            var_uvcoord = ngl_uvcoord;
        }
        """)
    frag = dedent("""\
        void main()
        {
            float x = floor(var_uvcoord.x * steps) / steps;
            x = var_uvcoord.y < 0.5 ? x : 1.0 - x;
            ngl_out_color[0] = vec4(x, 0.0, 0.0, 1.0);
            ngl_out_color[1] = vec4(0.0, x, 0.0, 1.0);
            ngl_out_color[2] = vec4(0.0, 0.0, x, 1.0);
        }
        """)
    depth = 3
    program = ngl.Program(vertex=vert, fragment=frag, nb_frag_output=depth)
    program.update_vert_out_vars(var_uvcoord=ngl.IOVec2())
    quad = ngl.Quad((-1, -1, 0), (2, 0, 0), (0, 2, 0))
    draw = ngl.Draw(quad, program)
    draw.update_frag_resources(steps=ngl.UniformFloat(value=_STEPS))
    texture = ngl.Texture3D(width=64, height=64, depth=depth, min_filter="nearest", mag_filter="nearest")
    rtt = ngl.RenderToTexture(draw, [texture], samples=samples)

    program = ngl.Program(vertex=_TEXTURE3D_VERT, fragment=_TEXTURE3D_FRAG)
    program.update_vert_out_vars(var_tex0_coord=ngl.IOVec2())
    draw = ngl.Draw(quad, program)
    draw.update_frag_resources(tex0=texture)

    return ngl.Group(children=[rtt, draw])


@test_render(tolerance=1)
@ngl.scene(width=128, height=128)
def texture_3d_from_mrt(cfg: ngl.SceneCfg):
    """Check that separately rendered RGB depth slices combine into stepped grayscale ramps."""
    return _get_texture_3d_from_mrt_scene(cfg)


@test_render(tolerance=1)
@ngl.scene(width=128, height=128)
def texture_3d_from_mrt_msaa(cfg: ngl.SceneCfg):
    """Check that multisample rendering resolves RGB depth slices into stepped grayscale ramps."""
    return _get_texture_3d_from_mrt_scene(cfg, 4)


_N = 8


@test_render(tolerance=1)
@ngl.scene(width=128, height=128)
def texture_mipmap(cfg: ngl.SceneCfg):
    """Check that fractional mip selection blends the checkerboard with its downsampled gray image."""
    black = (0, 0, 0, 255)
    white = (255, 255, 255, 255)
    p = _N // 2
    cb_data = array.array(
        "B",
        ((black + white) * p + (white + black) * p) * p,
    )
    cb_buffer = ngl.BufferUBVec4(data=cb_data)

    texture = ngl.Texture2D(
        width=_N,
        height=_N,
        min_filter="nearest",
        mipmap_filter="linear",
        data_src=cb_buffer,
    )

    vert = dedent("""\
        void main()
        {
            ngl_out_pos = ngl_projection_matrix * ngl_modelview_matrix * vec4(ngl_position, 1.0);
            var_uvcoord = ngl_uvcoord;
        }
        """)
    frag = dedent("""\
        void main()
        {
            ngl_out_color = textureLod(tex0, var_uvcoord, 0.5);
        }
        """)
    program = ngl.Program(vertex=vert, fragment=frag)
    program.update_vert_out_vars(var_uvcoord=ngl.IOVec2())

    quad = ngl.Quad((-1, -1, 0), (2, 0, 0), (0, 2, 0))
    draw = ngl.Draw(quad, program)
    draw.update_frag_resources(tex0=texture)

    return ngl.Group(children=[draw])


_TEXTURE_REFRAMING_VERT = """
void main()
{
    ngl_out_pos = ngl_projection_matrix * ngl_modelview_matrix * vec4(ngl_position, 1.0);

    /* Scale up from normalized [0,1] UV to centered [-1,1], swapping y-axis */
    vec2 coord = (tex0_coord_matrix * vec4(ngl_uvcoord, 0.0, 1.0)).xy * vec2(2.0, -2.0) + vec2(-1.0, 1.0);

    /* Moving the picture around is the opposite of moving its coordinates */
    coord = (inverse(reframing) * vec4(coord, 0.0, 1.0)).xy;

    /* Scale down from centered [-1,1] to normalized [0,1] UV, swapping y-axis */
    var_tex0_coord = coord * vec2(0.5, -0.5) + vec2(0.5, 0.5);
}
"""


_TEXTURE_REFRAMING_FRAG = """
void main()
{
    ngl_out_color = ngl_texvideo(tex0, var_tex0_coord);
}
"""


_TEXTURE_REFRAMING_DISCARD_FRAG = """
void main()
{
    if (any(lessThan(var_tex0_coord, vec2(0.0))) ||
        any(greaterThan(var_tex0_coord, vec2(1.0))))
        discard;

    ngl_out_color = ngl_texvideo(tex0, var_tex0_coord);
}
"""


def _get_texture_reframing_scene(d, wrap="default"):
    media = load_media("hamster")
    anim_pos_kf = [
        ngl.AnimKeyFrameVec3(0, (-1, -1, 0)),
        ngl.AnimKeyFrameVec3(d / 2, (1, 1, 0)),
        ngl.AnimKeyFrameVec3(d, (-1, -1, 0)),
    ]
    anim_angle_kf = [ngl.AnimKeyFrameFloat(0, 0), ngl.AnimKeyFrameFloat(d, 360)]
    tex = ngl.Texture2D(data_src=ngl.Media(filename=media.filename))

    reframing = ngl.Scale(ngl.Identity(), factors=(1.2, 1.2, 1))
    reframing = ngl.Rotate(reframing, angle=ngl.AnimatedFloat(anim_angle_kf))
    reframing = ngl.Translate(reframing, vector=ngl.AnimatedVec3(anim_pos_kf))

    frag = _TEXTURE_REFRAMING_DISCARD_FRAG if wrap == "discard" else _TEXTURE_REFRAMING_FRAG
    program = ngl.Program(vertex=_TEXTURE_REFRAMING_VERT, fragment=frag)
    program.update_vert_out_vars(var_tex0_coord=ngl.IOVec2())

    geometry = ngl.Quad(corner=(-0.8, -0.8, 0), width=(1.6, 0, 0), height=(0, 1.6, 0))
    draw = ngl.Draw(geometry, program)
    draw.update_frag_resources(tex0=tex)
    draw.update_vert_resources(reframing=ngl.UniformMat4(transform=reframing))
    return draw


@test_render(keyframes=5, tolerance=1)
@ngl.scene(width=320, height=320)
def texture_reframing(cfg: ngl.SceneCfg):
    """Check that a texture transform pans and rotates the video while clamping samples beyond its edges."""
    cfg.duration = d = 3
    return _get_texture_reframing_scene(d)


@test_render(keyframes=5, tolerance=1)
@ngl.scene(width=320, height=320)
def texture_reframing_wrap_discard(cfg: ngl.SceneCfg):
    """Check that transformed video samples outside the image are discarded."""
    cfg.duration = d = 3
    return _get_texture_reframing_scene(d, "discard")


@test_render(keyframes=5, tolerance=3, diff_threshold=0.005)
@ngl.scene(width=320, height=180)
def texture_masking(cfg: ngl.SceneCfg):
    """Check that the expanding text mask reveals the video over a gradient background."""
    media = load_media("cat")

    cfg.width, cfg.height = media.width, media.height
    cfg.duration = d = media.duration

    animkf = [
        ngl.AnimKeyFrameVec3(0, (0.5, 0.5, 1)),
        ngl.AnimKeyFrameVec3(d, (20, 20, 1), "exp_in"),
    ]

    return ngl.Group(
        children=[
            ngl.DrawGradient4(),
            ngl.DrawMask(
                content=ngl.Texture2D(
                    data_src=ngl.Media(filename=media.filename),
                ),
                mask=ngl.Texture2D(
                    data_src=ngl.Scale(
                        child=ngl.Text("CAT"),
                        factors=ngl.AnimatedVec3(animkf),
                        anchor=(0, -0.09, 0),
                    ),
                ),
                blend_mode="src_over",
            ),
        ]
    )
