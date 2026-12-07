#
# Copyright 2024-2026 Matthieu Bouron <matthieu.bouron@gmail.com>
# Copyright 2023 Nope Forge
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

project(
  'libnopegl',
  'c',
   default_options: ['c_std=c23,c2x'],
   license: 'Apache',
   meson_version: '>= 1.4.0',
   version: files('VERSION'),
)

# Source archives bundle the private utilities inside the project directory.
fs = import('fs')
libnopeutil_dir = fs.is_dir('libnopeutil') ? 'libnopeutil' : '../libnopeutil'
meson.add_dist_script(find_program('python3', 'python'), files(libnopeutil_dir / 'scripts/dist.py'))

conf_data = configuration_data()
version_array = meson.project_version().split('.')
conf_data.set('version_major', version_array[0])
conf_data.set('version_minor', version_array[1])
conf_data.set('version_micro', version_array[2])

host_system = host_machine.system()
cpu_family = host_machine.cpu_family()
cc = meson.get_compiler('c')

# meson currently (0.56.0) doesn't distinguish between macOS and iOS (the
# "darwin" identifier is shared), so we need to test explicitly.
# We are also checking for IPHONE and not IOS but since the latter is actually
# more specific (doesn't include tvOS and watchOS) we may want to consider
# switching to it at some point.
# See https://github.com/mesonbuild/meson/issues/7944 for more information
iphone_check = '''#include <TargetConditionals.h>
#if !TARGET_OS_IPHONE
#error not iphone
#endif'''
if host_system == 'darwin' and cc.compiles(iphone_check, name: 'iPhone target')
  host_system = 'iphone'
endif

conf_data.set10('HAVE_USELOCALE', cc.has_function('uselocale', prefix: '''
#define _POSIX_C_SOURCE 200809L
#include <locale.h>
#ifdef __APPLE__
# include <xlocale.h>
#endif
'''))

mandatory_builtins = [
  '__builtin_clz',
]
foreach builtin : mandatory_builtins
  if not cc.has_function(builtin)
    error('Builtin @0@ is not available'.format(builtin))
  endif
endforeach

install_rpath = get_option('rpath') ? get_option('prefix') / get_option('libdir') : ''

debug_opts = get_option('debug_opts')
conf_data.set10('TARGET_' + host_system.to_upper(), true)
conf_data.set10('ARCH_' + cpu_family.to_upper(), true)
conf_data.set10('DEBUG_GL', 'gl' in debug_opts)
conf_data.set10('DEBUG_VK', 'vk' in debug_opts)
conf_data.set10('DEBUG_GPU_CAPTURE', 'gpu_capture' in debug_opts)

if host_system == 'windows'
  if cc.get_id() == 'msvc'
    error('MSVC cl.exe is not supported, use clang-cl instead')
  elif cc.get_id() == 'clang-cl'
    add_project_arguments(['-D_CRT_SECURE_NO_WARNINGS'], language: 'c')
  else
    conf_data.set10('TARGET_MINGW_W64', true)
    add_project_arguments(['-D__USE_MINGW_ANSI_STDIO=1'], language: 'c')
  endif
endif

# This trim prefix is used to make __FILE__ starts from the source dir with
# out-of-tree builds.
# Adjusted from https://github.com/mesonbuild/meson/issues/7485
trim_prefix = run_command([
  find_program('python3'), '-c', 'import sys,os;print(os.path.relpath(*sys.argv[1:3]))',
  meson.current_source_dir(),
  meson.project_build_root(),
], check: true).stdout().strip()

project_args = cc.get_supported_arguments([
  '-Wshadow',
  '-Werror=missing-prototypes',
  '-Werror=pointer-arith',
  '-Werror=vla',
  '-Wformat=2',
  '-Wformat-signedness',
  '-Wignored-qualifiers',
  '-Wimplicit-fallthrough',
  '-Wlogical-op',
  '-Wundef',
  '-Wconversion',
  '-fmacro-prefix-map=@0@/='.format(trim_prefix),
  '-fno-math-errno',
  '-Wcast-function-type',
  '-Wcast-function-type-strict',
])
if cc.get_id() == 'clang-cl'
  project_args += ['-Wno-format-signedness', '-Wno-sign-conversion']
endif
add_project_arguments(project_args, language: 'c')

# Also apply to local generator targets such as gen_specs
# See https://github.com/mesonbuild/meson/issues/7940
add_project_arguments(project_args, language: 'c', native: true)

inc_dir = include_directories(
  'src',
  'src/include',
  libnopeutil_dir / 'src',
)

#
# Library main configuration
#

lib_version = '0.0.0'
lib_src = files(
  'src/aabb.c',
  'src/animation.c',
  'src/api.c',
  'src/atlas.c',
  'src/blend_mode.c',
  'src/colorconv.c',
  'src/deserialize.c',
  'src/distmap.c',
  'src/dot.c',
  'src/draw2d.c',
  'src/drawutils.c',
  'src/eval.c',
  'src/filterschain.c',
  'src/gaussian_blur.c',
  'src/geometry.c',
  'src/glsl_lexer.c',
  'src/graphics_state.c',
  'src/hud.c',
  'src/hwconv.c',
  'src/hwmap.c',
  'src/hwmap_common.c',
  'src/icc.c',
  'src/image.c',
  'src/image_atlas.c',
  'src/log.c',
  'src/ngl_config.c',
  'src/node_animatedbuffer.c',
  'src/node_animated.c',
  'src/node_animkeyframe.c',
  'src/node_block.c',
  'src/node_buffer.c',
  'src/node_camera.c',
  'src/node_canvas2d.c',
  'src/node_circle.c',
  'src/node_colorkey.c',
  'src/node_colorstats.c',
  'src/node_compute.c',
  'src/node_computeprogram.c',
  'src/node_customtexture.c',
  'src/node_draw.c',
  'src/node_drawcolor.c',
  'src/node_drawdisplace.c',
  'src/node_drawgradient.c',
  'src/node_drawhistogram.c',
  'src/node_drawmask.c',
  'src/node_drawnoise.c',
  'src/node_drawtexture.c',
  'src/node_drawwaveform.c',
  'src/node_drawpath2d.c',
  'src/node_drawrect2d.c',
  'src/node_effect2d.c',
  'src/node_effect2d_shader.c',
  'src/node_paint.c',
  'src/node_stroke2d.c',
  'src/node_mask.c',
  'src/node_drawpath.c',
  'src/node_fgblur.c',
  'src/node_filters.c',
  'src/node_fontface.c',
  'src/node_gblur.c',
  'src/node_geometry.c',
  'src/node_graph.c',
  'src/node_graph_edit.c',
  'src/node_gridlayout.c',
  'src/node_group.c',
  'src/node_group2d.c',
  'src/node_hblur.c',
  'src/node_identity.c',
  'src/node_io.c',
  'src/node2d.c',
  'src/node_eval.c',
  'src/node_media.c',
  'src/node_noise.c',
  'src/node_offscreencanvas2d.c',
  'src/node_path.c',
  'src/node_path2d.c',
  'src/node_pathkey.c',
  'src/node_program.c',
  'src/node_quad.c',
  'src/node_resourceprops.c',
  'src/node_rotate.c',
  'src/node_rotatequat.c',
  'src/node_rtt.c',
  'src/node_scale.c',
  'src/node_scissor.c',
  'src/node_skew.c',
  'src/node_smoothpath.c',
  'src/node_streamed.c',
  'src/node_streamedbuffer.c',
  'src/node_text.c',
  'src/node_text2d.c',
  'src/node_text2deffect.c',
  'src/node_textpath2d.c',
  'src/node_texteffect.c',
  'src/node_texture.c',
  'src/node_textureview.c',
  'src/node_time.c',
  'src/node_timerangefilter.c',
  'src/node_timerangefilter2d.c',
  'src/node_transform.c',
  'src/node_translate.c',
  'src/node_triangle.c',
  'src/node_uniform.c',
  'src/node_userselect.c',
  'src/node_userselect2d.c',
  'src/node_userswitch.c',
  'src/node_userswitch2d.c',
  'src/node_velocity.c',
  'src/nodes.c',
  'src/noise.c',
  'src/params.c',
  'src/pass.c',
  'src/path.c',
  'src/path2d.c',
  'src/path2d_boundary.c',
  'src/path2d_dash.c',
  'src/path2d_measure.c',
  'src/path2d_stroke.c',
  'src/path2d_trim.c',
  'src/pipeline.c',
  'src/precision.c',
  'src/renderpass.c',
  'src/resource.c',
  'src/rtt.c',
  'src/scene.c',
  'src/scope.c',
  'src/serialize.c',
  'src/shader2d.c',
  'src/slug.c',
  'src/text.c',
  'src/text_builtin.c',
  'src/text_external.c',
  'src/timerange.c',
  'src/transforms.c',
  'src/unicode.c',
  'src/utils/conic.c',
  'src/utils/cubic_to_quad.c',
  'src/utils/error.c',
  'src/utils/file.c',
  'src/utils/job_queue.c',
)

libnopeutil_src = files(
  libnopeutil_dir / 'src/libnopeutil/bstr.c',
  libnopeutil_dir / 'src/libnopeutil/crc32.c',
  libnopeutil_dir / 'src/libnopeutil/darray.c',
  libnopeutil_dir / 'src/libnopeutil/hmap.c',
  libnopeutil_dir / 'src/libnopeutil/memory.c',
  libnopeutil_dir / 'src/libnopeutil/refcount.c',
  libnopeutil_dir / 'src/libnopeutil/string.c',
  libnopeutil_dir / 'src/libnopeutil/thread.c',
  libnopeutil_dir / 'src/libnopeutil/time.c',
)
lib_src += libnopeutil_src

math_utils_src = files('src/math_utils.c')
if host_machine.cpu_family() == 'aarch64'
  math_utils_src += files('src/asm_aarch64.S')
endif
have_x86_intr = host_machine.cpu_family().startswith('x86') and cc.has_header('immintrin.h')
if have_x86_intr
  math_utils_src += files('src/simd_x86.c')
  conf_data.set10('HAVE_X86_INTR', true)
endif

lib_src += math_utils_src

hosts_cfg = {
  'linux': {
    'deps': ['x11'],
  },
  'darwin': {
    'frameworks': ['CoreVideo', 'CoreFoundation', 'AppKit', 'IOSurface'],
  },
  'android': {
    'libs': ['android'],
    'src': files(
      'src/ahb_texture_cache.c',
      'src/api_android.c',
      'src/jni_utils.c',
      'src/android_ctx.c',
      'src/android_utils.c',
      'src/android_imagereader.c',
    ),
  },
  'iphone': {
    'frameworks': ['CoreVideo', 'Foundation', 'UIKit', 'IOSurface'],
  },
}

lib_deps = [
  cc.find_library('m', required: false),
  dependency('libnopemedia', version: '>= 14.0.0'),
  dependency('libnopegpu', version: '>= 0.0.0'),
  dependency('libxxhash', version: '>= 0.8.3').partial_dependency(
    includes: true, compile_args: true),
  dependency('threads'),
]

host_cfg = hosts_cfg.get(host_system, {})
foreach dep : host_cfg.get('deps', [])
  lib_deps += dependency(dep)
endforeach
foreach dep : host_cfg.get('libs', [])
  lib_deps += cc.find_library(dep)
endforeach
if 'frameworks' in host_cfg
  lib_deps += dependency('appleframeworks', modules: host_cfg.get('frameworks'))
endif
lib_src += host_cfg.get('src', [])


#
# Text library dependencies
#

opt_text_libs = get_option('text-libraries')
dep_harfbuzz = dependency('harfbuzz', version: '>= 11.2.0', required: opt_text_libs)
dep_fribidi  = dependency('fribidi', required: opt_text_libs)
dep_harfbuzz_raster = dependency('harfbuzz-raster', version: '>= 13.1.0', required: opt_text_libs)
have_text_libs = dep_harfbuzz.found() and dep_harfbuzz_raster.found() and dep_fribidi.found()
if have_text_libs
  lib_deps += [dep_harfbuzz, dep_harfbuzz_raster, dep_fribidi]
  lib_src += files(
    'src/text2d_band.c',
    'src/text2d_font.c',
    'src/text2d_layout.c',
  )
  conf_data.set10('HAVE_TEXT_LIBRARIES', true)
else
  conf_data.set10('HAVE_TEXT_LIBRARIES', false)
endif

#
# ICC profiles dependency
#

dep_lcms2 = dependency('lcms2', required: get_option('lcms2'))
if dep_lcms2.found()
  lib_deps += dep_lcms2
endif
conf_data.set10('HAVE_LCMS2', dep_lcms2.found())

#
# VAAPI dependency
#

libva_version = '>= 1.1.0'
vaapi_enabled = false

opt_wayland = get_option('wayland')
dep_wayland_client = dependency('wayland-client', required: opt_wayland)
dep_wayland_egl    = dependency('wayland-egl',    required: opt_wayland)
if dep_wayland_client.found() and dep_wayland_egl.found()
  lib_deps += [dep_wayland_client, dep_wayland_egl]
  conf_data.set10('HAVE_WAYLAND', true)
endif

opt_vaapi_x11 = get_option('vaapi-x11')
dep_libva_x11 = dependency('libva-x11', version: libva_version, required: opt_vaapi_x11)
dep_libva_x11_drm = dependency('libva-drm', version: libva_version, required: opt_vaapi_x11)
if dep_libva_x11.found() and dep_libva_x11_drm.found()
  vaapi_enabled = true
  lib_deps += [dep_libva_x11, dep_libva_x11_drm]
  conf_data.set10('HAVE_VAAPI_X11', true)
endif

opt_vaapi_wayland = get_option('vaapi-wayland')
dep_libva_wayland = dependency('libva-wayland', version: libva_version, required: opt_vaapi_wayland)
dep_libva_wayland_drm = dependency('libva-drm', version: libva_version, required: opt_vaapi_wayland)
if dep_libva_wayland.found() and dep_libva_wayland_drm.found()
  vaapi_enabled = true
  lib_deps += [dep_libva_wayland, dep_libva_wayland_drm]
  conf_data.set10('HAVE_VAAPI_WAYLAND', true)
endif

if vaapi_enabled
  lib_src += files('src/vaapi_ctx.c')
  conf_data.set10('HAVE_VAAPI', true)
endif


#
# GPU Capture Options
#

if 'gpu_capture' in debug_opts
  renderdoc_dir = get_option('renderdoc_dir')
  renderdoc_include_dir = ''
  if host_system == 'windows'
    renderdoc_include_dir = renderdoc_dir
  else
    renderdoc_include_dir = renderdoc_dir / 'include'
  endif
  if cc.has_header(renderdoc_include_dir / 'renderdoc_app.h', required: true)
    lib_deps += declare_dependency(include_directories: renderdoc_include_dir)
    lib_deps += cc.find_library('dl', required: host_system == 'linux')
  endif
endif


#
# Graphic backend dependencies
#

gbackends_cfg = {
  'gl': {
    'src': files(
      'src/backends/gl/api_gl.c',
      'src/backends/gl/hwmap_gl.c',
    ),
    'cfg': 'BACKEND_GL',
    'hosts_cfg': {
      'linux': {
      },
    },
  },
  'gles': {
    'src': files(
      'src/backends/gl/api_gl.c',
      'src/backends/gl/hwmap_gl.c',
    ),
    'cfg': 'BACKEND_GLES',
    'hosts_cfg': {
      'linux': {
      },
      'android': {
        'src': files('src/backends/gl/hwmap_mediacodec_gl.c'),
      },
    },
  },
  'vk': {
    'src': files(
      'src/backends/vk/api_vk.c',
      'src/backends/vk/hwmap_vk.c',
    ),
    'cfg': 'BACKEND_VK',
    'hosts_cfg': {
      'linux': {
      },
      'darwin': {
        'src': files(
          'src/backends/vk/hwmap_videotoolbox_darwin_vk.m',
        ),
        'frameworks': ['Metal', 'QuartzCore', 'CoreGraphics', 'IOKit'],
      },
      'android': {
        'src': files('src/backends/vk/hwmap_mediacodec_vk.c'),
      },
      'iphone': {
        'src': files(
          'src/backends/vk/hwmap_videotoolbox_darwin_vk.m',
        ),
        'frameworks': ['Metal', 'QuartzCore', 'CoreGraphics'],
      },
      'windows': {
      },
    },
  },
}

if host_system in ['darwin', 'iphone']
  add_languages('objc')
endif

# Additional search paths for find_library
extra_library_dirs = get_option('extra_library_dirs')
extra_include_dirs = get_option('extra_include_dirs')

foreach gbackend_name, gbackend_cfg : gbackends_cfg
  opt_gbackend = get_option('gbackend-' + gbackend_name)
  if opt_gbackend.disabled()
    continue
  endif
  hosts_backend_cfg = gbackend_cfg.get('hosts_cfg')
  if host_system not in hosts_backend_cfg
    continue
  endif
  host_backend_cfg = hosts_backend_cfg.get(host_system)
  gbackend_deps = []
  foreach dep : host_backend_cfg.get('deps', [])
    gbackend_deps += dependency(dep, required: opt_gbackend)
  endforeach
  foreach lib : host_backend_cfg.get('libs', [])
    # We need to call find_library() twice because specifying the dirs
    # parameter inhibits system library detection.
    # See: https://github.com/mesonbuild/meson/issues/10120
    dep = cc.find_library(lib, required: false)
    if not dep.found()
      dep = cc.find_library(lib, required: opt_gbackend, dirs: extra_library_dirs)
      if dep.found()
        gbackend_deps += declare_dependency(include_directories: extra_include_dirs)
      endif
    endif
    gbackend_deps += dep
  endforeach
  if 'frameworks' in host_backend_cfg
    gbackend_deps += dependency('appleframeworks', modules: host_backend_cfg.get('frameworks'), required: opt_gbackend)
  endif

  all_dep_found = true
  foreach dep : gbackend_deps
    all_dep_found = all_dep_found and dep.found()
  endforeach
  message('backend: @0@ enabled: @1@'.format(gbackend_name, all_dep_found.to_string()))
  if all_dep_found

    if gbackend_name in ['gl', 'gles'] and vaapi_enabled
      lib_src += files('src/backends/gl/hwmap_vaapi_gl.c')
    endif

    if gbackend_name == 'vk' and vaapi_enabled
      lib_src += files('src/backends/vk/hwmap_vaapi_vk.c')
    endif

    lib_src += gbackend_cfg.get('src')
    lib_src += host_backend_cfg.get('src', [])
    lib_deps += gbackend_deps
    conf_data.set10(gbackend_cfg.get('cfg'), true)
    if 'cfg' in host_backend_cfg
      conf_data.set10(host_backend_cfg.get('cfg'), true)
    endif
  endif
endforeach


#
# GLSL to C (header)
#
shaders = {
  'blur_gaussian.vert': 'blur_gaussian_vert.h',
  'blur_gaussian.frag': 'blur_gaussian_frag.h',
  'blur_common.vert': 'blur_common_vert.h',
  'blur_downsample.frag': 'blur_downsample_frag.h',
  'blur_upsample.frag': 'blur_upsample_frag.h',
  'blur_interpolate.frag': 'blur_interpolate_frag.h',
  'blur_hexagonal.vert': 'blur_hexagonal_vert.h',
  'blur_hexagonal_pass1.frag': 'blur_hexagonal_pass1_frag.h',
  'blur_hexagonal_pass2.frag': 'blur_hexagonal_pass2_frag.h',
  'colorstats_init.comp': 'colorstats_init_comp.h',
  'colorstats_sumscale.comp': 'colorstats_sumscale_comp.h',
  'colorstats_waveform.comp': 'colorstats_waveform_comp.h',
  'draw2d.frag': 'draw2d_frag.h',
  'draw2d.vert': 'draw2d_vert.h',
  'drawpath.frag': 'drawpath_frag.h',
  'drawpath.vert': 'drawpath_vert.h',
  'drawrect.frag': 'drawrect_frag.h',
  'drawrect.vert': 'drawrect_vert.h',
  'effect2d_composite.vert': 'effect2d_composite_vert.h',
  'distmap.frag': 'distmap_frag.h',
  'distmap.vert': 'distmap_vert.h',
  'filter_alpha.glsl': 'filter_alpha.h',
  'filter_contrast.glsl': 'filter_contrast.h',
  'filter_exposure.glsl': 'filter_exposure.h',
  'filter_inversealpha.glsl': 'filter_inversealpha.h',
  'filter_linear2srgb.glsl': 'filter_linear2srgb.h',
  'filter_opacity.glsl': 'filter_opacity.h',
  'filter_premult.glsl': 'filter_premult.h',
  'filter_saturation.glsl': 'filter_saturation.h',
  'filter_selector.glsl': 'filter_selector.h',
  'filter_srgb2linear.glsl': 'filter_srgb2linear.h',
  'hdr_hlg2sdr.frag': 'hdr_hlg2sdr_frag.h',
  'hdr_pq2sdr.frag': 'hdr_pq2sdr_frag.h',
  'helper_misc_utils.glsl': 'helper_misc_utils_glsl.h',
  'helper_noise.glsl': 'helper_noise_glsl.h',
  'helper_oklab.glsl': 'helper_oklab_glsl.h',
  'helper_srgb.glsl': 'helper_srgb_glsl.h',
  'hwconv.frag': 'hwconv_frag.h',
  'hwconv_colormap.frag': 'hwconv_colormap_frag.h',
  'hwconv.vert': 'hwconv_vert.h',
  'path.frag': 'path_frag.h',
  'path.vert': 'path_vert.h',
  'source_color.frag': 'source_color_frag.h',
  'source_color.vert': 'source_color_vert.h',
  'source_displace.frag': 'source_displace_frag.h',
  'source_displace.vert': 'source_displace_vert.h',
  'source_gradient.frag': 'source_gradient_frag.h',
  'source_gradient.vert': 'source_gradient_vert.h',
  'source_gradient4.frag': 'source_gradient4_frag.h',
  'source_gradient4.vert': 'source_gradient4_vert.h',
  'source_histogram.frag': 'source_histogram_frag.h',
  'source_histogram.vert': 'source_histogram_vert.h',
  'source_mask.frag': 'source_mask_frag.h',
  'source_mask.vert': 'source_mask_vert.h',
  'source_noise.frag': 'source_noise_frag.h',
  'source_noise.vert': 'source_noise_vert.h',
  'source_texture.frag': 'source_texture_frag.h',
  'source_texture.vert': 'source_texture_vert.h',
  'source_texture_discard.frag': 'source_texture_discard_frag.h',
  'source_waveform.frag': 'source_waveform_frag.h',
  'source_waveform.vert': 'source_waveform_vert.h',
  'text_bg.frag': 'text_bg_frag.h',
  'text_bg.vert': 'text_bg_vert.h',
  'text_chars.frag': 'text_chars_frag.h',
  'text_chars.vert': 'text_chars_vert.h',
  'text_slug.frag': 'text_slug_frag.h',
  'text2d.frag': 'text2d_frag.h',
  'text2d_background.frag': 'text2d_background_frag.h',
  'text2d_background.vert': 'text2d_background_vert.h',
  'text2d_background_path.vert': 'text2d_background_path_vert.h',
  'text2d.vert': 'text2d_vert.h',
  'text_slug.vert': 'text_slug_vert.h',
}
glsl2c = find_program('scripts/glsl2c.py')
shaders_h = []
foreach shader_file, header_file : shaders
  shaders_h += custom_target(
    shader_file,
    command: [glsl2c, '@INPUT@', '@OUTPUT@', '@DEPFILE@'],
    input: files('src/glsl' / shader_file),
    output: header_file,
    depfile: header_file + '.d',
    env: {'PYTHONIOENCODING': 'UTF-8'}
  )
endforeach
lib_src += shaders_h


#
# Library
#

foreach output : ['nopeutil_prefix.h', 'nopeutil_prefix.cfg']
  configure_file(
    input: libnopeutil_dir / 'scripts/prefix.py',
    output: output,
    command: [find_program('python3'), '@INPUT@', 'ngli', '@OUTPUT@'],
  )
endforeach

configure_file(output: 'config.h', configuration: conf_data)

lib_c_args = []
if get_option('default_library') == 'shared'
  lib_c_args += '-DBUILD_NOPEGL_SHARED_LIB'
else
  lib_c_args += '-DUSE_NOPEGL_STATIC_LIB'
endif


# Create nopegl version data for rc
nopegl_version_cdata = configuration_data()
nopegl_version_cdata.set('NOPEGL_COPYRIGHT', 'Copyright Nope Forge')
nopegl_version_cdata.set('NOPEGL_MAJOR_VERSION', version_array[0])
nopegl_version_cdata.set('NOPEGL_MINOR_VERSION', version_array[1])
nopegl_version_cdata.set('NOPEGL_MICRO_VERSION', version_array[2])
nopegl_version_cdata.set('NOPEGL_VERSION', meson.project_version())

# Add properties information with a rc file for the DLL under Windows
if cc.get_id() == 'clang-cl'
  nopegl_rc = configure_file(
    input: 'nopegl.rc.in',
    output: 'nopegl.rc',
    configuration: nopegl_version_cdata,
  )
  lib_src += import('windows').compile_resources(nopegl_rc)
endif

libnopegl = library(
  'nopegl',
  lib_src,
  dependencies: lib_deps,
  install: true,
  install_rpath: install_rpath,
  version: meson.project_version(),
  c_args: lib_c_args,
  gnu_symbol_visibility: 'hidden',
  include_directories: inc_dir,
)
subdir('src/include/nopegl')

pkg = import('pkgconfig')
pkg_extra_cflags = []

if get_option('default_library') == 'static'
  pkg_extra_cflags += '-DUSE_NOPEGL_STATIC_LIB'
endif

pkg.generate(
  libnopegl,
  name: 'libnopegl',  # not specifying the name would fallback on "nopegl.pc" instead of "libnopegl.pc"
  description: 'Node/Graph based graphics engine',
  extra_cflags: pkg_extra_cflags,
  variables: ['datarootdir=${prefix}/share'],
)


#
# Specifications
#

copyfile = find_program('scripts/copyfile.py')
specs_filename = 'nodes.specs'
dest_datadir = get_option('datadir') / 'nopegl'
install_data(files(specs_filename), install_dir: dest_datadir)

gen_specs = executable(
  'gen_specs',
  lib_src + files('src/gen_specs.c'),
  dependencies: lib_deps,
  build_by_default: false,
  native: true,
  include_directories: inc_dir,
  c_args: '-DINCLUDE_DOCSTRINGS',
)
specs_file = custom_target(
  specs_filename,
  command: gen_specs,
  capture: true,
  output: specs_filename,
)
run_target(
  'updatespecs',
  command: [copyfile, specs_file, meson.current_source_dir()],
)


# The generated lexer is checked in; Flex is only needed for regeneration.
flex = find_program('flex', required: false, native: true)
if flex.found()
  glsl_lexer = custom_target(
    'glsl_lexer',
    input: 'src/glsl_lexer.l',
    output: 'glsl_lexer.c',
    command: [flex, '--noline', '--outfile=@OUTPUT@', '@INPUT@'],
  )
  run_target(
    'updateglsllexer',
    command: [copyfile, glsl_lexer, meson.current_source_dir() / 'src'],
  )
endif


#
# Tests
#

utils_src = files('src/utils/error.c') + libnopeutil_src

test_progs = {
  'Assembly': {
    'exe': 'test_asm',
    'src': files('src/test_asm.c') + math_utils_src,
  },
  'Color convertion': {
    'exe': 'test_colorconv',
    'src': files('src/test_colorconv.c', 'src/colorconv.c', 'src/log.c') + utils_src + math_utils_src,
  },
  'Dynamic array': {
    'exe': 'test_darray',
    'src': files(libnopeutil_dir / 'tests/test_darray.c') + utils_src,
  },
  'Draw utils': {
    'exe': 'test_draw',
    'src': files('src/test_draw.c', 'src/drawutils.c', 'src/log.c', ) + utils_src,
    'args': ['ngl-test.ppm']
  },
  'Eval': {
    'exe': 'test_eval',
    'src': files('src/test_eval.c', 'src/eval.c', 'src/log.c') + utils_src,
  },
  'GLSL lexer': {
    'exe': 'test_glsl_lexer',
    'src': files('src/test_glsl_lexer.c', 'src/glsl_lexer.c') + utils_src,
  },
  'Hash map': {
    'exe': 'test_hmap',
    'src': files(libnopeutil_dir / 'tests/test_hmap.c') + utils_src,
  },
  'Hash map - custom': {
    'exe': 'test_hmap_custom',
    'src': files(libnopeutil_dir / 'tests/test_hmap_custom.c') + utils_src,
  },
  'Math utils': {
    'exe': 'test_math_utils',
    'src': files('src/test_math_utils.c') + math_utils_src,
  },
  'Noise': {
    'exe': 'test_noise',
    'src': files('src/test_noise.c', 'src/noise.c', 'src/log.c') + utils_src,
  },
  'Path 2D': {
    'exe': 'test_path2d',
    'src': files('src/test_path2d.c', 'src/path2d.c', 'src/path2d_boundary.c', 'src/path2d_dash.c', 'src/path2d_measure.c', 'src/path2d_stroke.c', 'src/path2d_trim.c', 'src/log.c', 'src/utils/cubic_to_quad.c') + utils_src,
  },
  'Path': {
    'exe': 'test_path',
    'src': files('src/test_path.c', 'src/path.c', 'src/log.c', ) + math_utils_src + utils_src,
  },
  'Unicode': {
    'exe': 'test_unicode',
    'src': files('src/test_unicode.c', 'src/unicode.c'),
    'args': files('src/data/LineBreakTest.txt', 'src/data/GraphemeBreakTest.txt'),
  },
  'Text 2D layout': {
    'exe': 'test_text2d_layout',
    'src': files('src/test_text2d_layout.c'),
    'objects': libnopegl.extract_all_objects(recursive: true),
    'c_args': lib_c_args,
    'args': files('../tests/assets/fonts/Quicksand-Medium.ttf', '../tests/assets/fonts/Cairo-SemiBold.ttf',
                  '../tests/assets/fonts/TsukimiRounded-Regular.ttf', '../tests/assets/fonts/NotoColorEmoji-Subset.ttf',
                  '../tests/assets/fonts/NotoColorEmojiCOLRv1-Subset.ttf'),
    'text': true,
  },
  '2D shader assembly': {
    'exe': 'test_shader2d',
    'src': files('src/test_shader2d.c'),
    'objects': libnopegl.extract_all_objects(recursive: true),
    'c_args': lib_c_args,
  },
  'Scene topology': {
    'exe': 'test_scene',
    'src': files('src/test_scene.c'),
    'objects': libnopegl.extract_all_objects(recursive: true),
    'c_args': lib_c_args,
  },
  'Prefetch timing': {
    'exe': 'test_prefetch',
    'src': files('src/test_prefetch.c'),
    'objects': libnopegl.extract_all_objects(recursive: true),
    'c_args': lib_c_args,
  },
  'Utils': {
    'exe': 'test_utils',
    'src': files(libnopeutil_dir / 'tests/test_utils.c') + utils_src,
  },
}

if get_option('tests')
  foreach test_key, test_data : test_progs
    if test_data.get('text', false) and not have_text_libs
      continue
    endif
    exe = executable(
      test_data.get('exe'),
      test_data.get('src'),
      objects: test_data.get('objects', []),
      c_args: test_data.get('c_args', []),
      dependencies: lib_deps,
      build_by_default: false,
      install: false,
      include_directories: inc_dir,
    )
    test(test_key, exe, args: test_data.get('args', []))
  endforeach
endif
