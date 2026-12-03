#
# Copyright 2026 Matthieu Bouron <matthieu.bouron@gmail.com>
# Copyright 2022 GoPro Inc.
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


def py_bindings_duplicate_release():
    import subprocess
    import sys

    # Native deletion logs expose ownership hidden by the Python wrapper. Run
    # separately so changing the global log level does not affect other tests.
    output = subprocess.check_output(
        [
            sys.executable,
            "-c",
            textwrap.dedent("""
                import pynopegl as ngl
                ngl.log_set_min_level(ngl.Log.VERBOSE)
                root = ngl.Group(children=[ngl.Identity()])
                dup = root.duplicate(duplicate_resources=True)
                del dup
                del root
            """),
        ],
        stderr=subprocess.STDOUT,
        text=True,
    )
    assert output.count("DELETE ") == 4, output


def py_bindings_allow_node():
    c = ngl.Camera(eye=(0, 1, 0))
    assert c.set_eye(ngl.EvalVec3()) == 0
    assert c.set_eye(1, 0, 0) == 0

    c = ngl.Camera(eye=ngl.NoiseVec3())
    assert c.set_eye(1, 0, 0) == 0
    assert c.set_eye(ngl.UniformVec3()) == 0

    r = ngl.Rotate(angle=30)
    assert r.set_angle(ngl.NoiseFloat()) == 0
    assert r.set_angle(-45) == 0

    r = ngl.Rotate(angle=ngl.EvalFloat())
    assert r.set_angle(90) == 0
    assert r.set_angle(ngl.UniformFloat()) == 0

    effect = ngl.Effect2D(enabled=ngl.UniformBool(value=False))
    assert effect.set_enabled(ngl.UniformBool(value=True)) == 0

    effect = ngl.Effect2D(bounds="rect", rect=(0.0, 0.0, 16.0, 16.0), enabled=False)
    assert effect.set_enabled(True) == 0
    assert effect.set_bounds("canvas") == 0

    shader = ngl.Effect2DShader(
        glsl="vec4 main(const ngl_FragmentInput frag) { return ngl_texture_sample(frag); }",
        start=1.0,
        end=2.0,
    )
    assert shader.set_range(2.0, 3.0) == 0
    assert shader.set_start(2.0) == 0
    assert shader.set_end(3.0) == 0
    ngl.Effect2D(shaders=[shader])


def py_bindings_dict():
    foo = ngl.UniformVec3(value=(1, 2, 3), label="foo-node")
    assert foo.set_value(3, 2, 1) == 0
    draw = ngl.Draw(vert_resources=dict(foo=foo))

    assert draw.set_label("r") == 0
    # Delete the previous entry and add another
    ret = draw.update_vert_resources(
        foo=None,
        bar=ngl.UniformFloat(value=4, label="bar-node"),
    )
    assert ret == 0
    # Update by using a dict
    ret = draw.update_vert_resources(
        dict(
            foo=ngl.UniformVec2(),
            bar=ngl.EvalFloat(),
        )
    )
    assert ret == 0


def py_bindings_f64s():
    kf = ngl.AnimKeyFrameFloat(easing_args=[1.2, 4.6])
    assert kf.add_easing_args(-0.4, 10.2, 7.3) == 0


def py_bindings_u32s():
    effect = ngl.Text2DEffect(parts=[3, 0])
    assert effect.add_parts(7, 1) == 0
    assert effect._param_swap_elem("parts", 0, 3) == 0
    assert effect._param_move_elem("parts", 3, 1) == 0
    assert effect._param_swap_elem("parts", 0, 4) != 0
    try:
        effect.add_parts(-1)
    except OverflowError:
        pass
    else:
        assert False


def py_bindings_flags():
    draw = ngl.DrawColor()
    assert draw.set_color_write_mask("r+g+b+a") == 0
    assert draw.set_color_write_mask("r+a") == 0
    assert draw.set_color_write_mask("") == 0
    assert draw.set_color_write_mask("0") == 0
    assert draw.set_color_write_mask("unset") != 0
    assert draw.set_color_write_mask("x") != 0


def py_bindings_no_param():
    """Nodes with no param (but still inherit the common parameters)"""

    # Identity directly inherits from the common node
    ident = ngl.Identity(label="id")
    assert ident.set_label("ID") == 0

    # IOVars have an intermediate inheritance before the common node
    iovar = ngl.IOVec3(label="io")
    assert iovar.set_label("IO") == 0


def py_bindings_nodes():
    emptygroup = ngl.Group(children=[])
    assert emptygroup.add_children() == 0
    first = ngl.Identity()
    second = ngl.Group()
    group = ngl.Group(children=[first, second])
    added = [ngl.Group(), ngl.Identity()]
    assert group.add_children(*added) == 0
    inserted = [ngl.Group(), ngl.Identity()]
    assert group.insert_children(1, *inserted) == 0
    assert group.move_children(0, 3) == 0
    assert group.remove_children(*inserted) == 0
    assert ngl.UniformFloat().is_shareable()
    assert ngl.CustomTexture().is_shareable()
    assert not group.is_shareable()
    assert group.reparent_child(emptygroup, first) == 0

    assert group.insert_children(-1, first) == ngl.Error.INVALID_ARG
    for from_, to in ((-1, 0), (0, -1)):
        assert group.move_children(from_, to) == ngl.Error.INVALID_ARG
        assert group.swap_children(from_, to) == ngl.Error.INVALID_ARG


def py_bindings_rational():
    streamed_int = ngl.StreamedInt(timebase=(1, 90000))
    assert streamed_int.set_timebase((3, 4)) == 0


def py_bindings_wrong_param():
    try:
        ngl.Group(dont="exist")
    except Exception:
        pass
    else:
        assert False


def py_bindings_scene_uninitialized():
    """A scene needs a root node for serialization and deserialization"""
    scene = ngl.Scene()
    for serialize in (scene.serialize, scene.dot):
        try:
            serialize()
        except Exception:
            pass
        else:
            assert False, f"{serialize.__name__}() must fail on an uninitialized scene"

    header = textwrap.dedent(f"""\
        # Nope.GL v{ngl.__version__}
        # duration=403ZE000000000000
        # canvas=0x0
        # framerate=60/1
        """)
    try:
        ngl.Scene.from_string(header)
    except Exception:
        pass
    else:
        assert False, "a serialized scene without a node must fail"


def py_bindings_evaluate_failure():
    """Reject missing keyframes and quaternion evaluation as a matrix"""
    no_keyframes = [cls() for cls in (ngl.AnimatedFloat, ngl.AnimatedVec2, ngl.AnimatedVec3, ngl.AnimatedVec4)]
    quat_as_mat4 = ngl.AnimatedQuat(keyframes=[ngl.AnimKeyFrameQuat(0, (0, 0, 0, 1))], as_mat4=True)
    for anim in (*no_keyframes, quat_as_mat4):
        try:
            anim.evaluate(0)
        except Exception:
            pass
        else:
            assert False, f"evaluating {anim} must fail"
