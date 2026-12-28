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

import pynopegl as ngl
from pynopegl_utils.tests.cmp_render import test_render
from pynopegl_utils.toolbox.colors import COLORS


def _get_userlive_switch_func():
    scene0 = ngl.DrawColor(COLORS.white, geometry=ngl.Circle())
    scene1 = ngl.DrawColor(COLORS.red, geometry=ngl.Quad())
    scene2 = ngl.DrawColor(COLORS.azure, geometry=ngl.Triangle())

    switch0 = ngl.UserSwitch(ngl.Scale(scene0, factors=(1 / 3, 1 / 3, 1 / 3), anchor=(-1, 0, 0)))
    switch1 = ngl.UserSwitch(ngl.Scale(scene1, factors=(1 / 2, 1 / 2, 1 / 2)))
    switch2 = ngl.UserSwitch(ngl.Scale(scene2, factors=(1 / 3, 1 / 3, 1 / 3), anchor=(1, 0, 0)))

    def keyframes_callback(t_id):
        # Build a "random" composition of switches
        switch0.set_enabled(t_id % 2 == 0)
        switch1.set_enabled(t_id % 3 == 0)
        switch2.set_enabled(t_id % 4 == 0)

    @test_render(
        width=128,
        height=128,
        keyframes=10,
        keyframes_callback=keyframes_callback,
        tolerance=1,
        exercise_serialization=False,
    )
    @ngl.scene(controls=dict(s0=ngl.scene.Bool(), s1=ngl.scene.Bool(), s2=ngl.scene.Bool()))
    def scene_func(cfg: ngl.SceneCfg, s0_enabled=True, s1_enabled=True, s2_enabled=True):
        """Check that live switches independently show and hide the circle, quad and triangle."""
        switch0.set_enabled(s0_enabled)
        switch1.set_enabled(s1_enabled)
        switch2.set_enabled(s2_enabled)
        return ngl.Group(children=[switch0, switch1, switch2])

    return scene_func


def _make_translated_quad(translate, color=COLORS.white):
    return ngl.Translate(
        ngl.DrawColor(
            color,
            opacity=0.5,
            geometry=ngl.Quad(),
            blend_mode="src_over",
        ),
        vector=translate,
    )


def _get_userlive_select_func():
    below = (0.5 - 2 / 3, 0.5 - 1 / 3, 0)
    above = (0.5 - 1 / 3, 0.5 - 2 / 3, 0)

    # Select has 3 branches, each with a distinct color
    select = ngl.UserSelect(
        branches=[
            _make_translated_quad(above),
            _make_translated_quad(above, COLORS.red),
            _make_translated_quad(above, COLORS.azure),
        ]
    )

    def keyframes_callback(t_id):
        # 4 states: the 3 branches and one extra for nothing (branch ID
        # overflow). We remain on each state for 2 frames.
        select.set_branch((t_id // 2) % 4)

    @test_render(
        width=128,
        height=128,
        keyframes=8,
        keyframes_callback=keyframes_callback,
        tolerance=1,
        exercise_serialization=False,
    )
    @ngl.scene(controls=dict(branch=ngl.scene.Range([0, 3])))
    def scene_func(cfg: ngl.SceneCfg, branch=0):
        """Check that live selection displays one colored quad and hides it for an out-of-range branch."""
        select.set_branch(branch)
        return ngl.Group(children=[_make_translated_quad(below), select])

    return scene_func


userlive_switch = _get_userlive_switch_func()
userlive_select = _get_userlive_select_func()
