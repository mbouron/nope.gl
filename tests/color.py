#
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


import pynopegl as ngl
from pynopegl_utils.tests.cmp_render import test_render


def _get_anim_color_scene_func(c0, c1, space):
    @test_render(keyframes=10, tolerance=1)
    @ngl.scene(width=128, height=128)
    def scene_func(cfg: ngl.SceneCfg):
        """Check that colors interpolate in the selected space and hold their values outside the keyframe range."""
        cfg.duration = 5
        color_animkf = [
            # Start at t=1 and end 1s earlier so that it tests the underflow
            # and overflow of the animation
            ngl.AnimKeyFrameColor(1, c0),
            ngl.AnimKeyFrameColor(cfg.duration - 1, c1),
        ]
        ucolor = ngl.AnimatedColor(color_animkf, space=space)
        return ngl.DrawColor(ucolor)

    return scene_func


def _get_static_color_scene_func(c, space):
    @test_render(keyframes=1, tolerance=1)
    @ngl.scene(width=128, height=128)
    def scene_func(cfg: ngl.SceneCfg):
        """Check that a uniform color in the selected space fills the viewport."""
        return ngl.DrawColor(color=ngl.UniformColor(c, space=space))

    return scene_func


color_anim_srgb = _get_anim_color_scene_func((1.0, 0.5, 0.0), (0.0, 0.6, 1.0), "srgb")
color_anim_hsl = _get_anim_color_scene_func((0.6, 0.9, 0.4), (0.1, 0.5, 0.6), "hsl")
color_anim_hsv = _get_anim_color_scene_func((0.3, 0.7, 0.6), (1.0, 1.0, 0.7), "hsv")


@test_render(keyframes=(0, 1, 2, 4), tolerance=1)
@ngl.scene(width=128, height=128)
def color_anim_srgb_black_to_white(cfg: ngl.SceneCfg):
    """Check that linear-light interpolation encodes the black-to-white midpoint as 188/255 in sRGB."""
    cfg.duration = 4
    color_animkf = [
        ngl.AnimKeyFrameColor(0, (0.0, 0.0, 0.0)),
        ngl.AnimKeyFrameColor(cfg.duration, (1.0, 1.0, 1.0)),
    ]
    return ngl.DrawColor(ngl.AnimatedColor(color_animkf))


color_static_srgb = _get_static_color_scene_func((1.0, 0.5, 0.0), "srgb")
color_static_hsl = _get_static_color_scene_func((0.6, 0.9, 0.4), "hsl")
color_static_hsv = _get_static_color_scene_func((0.3, 0.7, 0.6), "hsv")


@test_render(keyframes=10, tolerance=1)
@ngl.scene(width=128, height=128)
def color_negative_values_srgb(cfg: ngl.SceneCfg):
    """Check that a gradient handles negative color components from uniforms and animation overshoot."""
    cfg.duration = 5
    kfs = [
        # The elastic_in easing has the special property to undershoot under 0
        ngl.AnimKeyFrameVec3(-5, value=(0.0, 0.0, 0.0)),
        ngl.AnimKeyFrameVec3(5, value=(0.0, 0.0, 1.0), easing="elastic_in"),
    ]
    color0 = ngl.AnimatedVec3(keyframes=kfs)
    color1 = ngl.UniformVec3(value=(-1.0, -1.0, 1.0))
    return ngl.DrawGradient(color0=color0, color1=color1, linear=True)
