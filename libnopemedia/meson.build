project(
  'nope.media',
  'c',
  default_options: ['c_std=c23,c2x'],
  license: 'LGPL-2.1',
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
cc = meson.get_compiler('c')

install_rpath = get_option('rpath') ? get_option('prefix') / get_option('libdir') : ''

if host_system == 'windows'
  if cc.get_id() == 'msvc'
    error('MSVC cl.exe is not supported, use clang-cl instead')
  elif cc.get_id() == 'clang-cl'
    add_project_arguments(['-D_CRT_SECURE_NO_WARNINGS'], language: 'c')
  endif
endif

# This trim prefix is used to make __FILE__ starts from the source dir with
# out-of-tree builds.
# Adjusted from https://github.com/mesonbuild/meson/issues/7485
trim_prefix = run_command([
  find_program('python'), '-c', 'import sys,os;print(os.path.relpath(*sys.argv[1:3]))',
  meson.current_source_dir(),
  meson.project_build_root(),
], check: true).stdout().strip()

add_project_arguments(
  cc.get_supported_arguments([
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
    '-fno-math-errno',
    '-Wcast-function-type',
    '-Wcast-function-type-strict',
    '-fmacro-prefix-map=@0@/='.format(trim_prefix),
  ]),
  language: 'c',
)

if get_option('trace')
  add_project_arguments('-DENABLE_DBG=1', language: 'c')
endif


#
# Dependencies, sometimes shared with the tools and tests
#

lib_deps = [
  cc.find_library('m', required: false),
  dependency('threads'),
  dependency('libavformat', version: '>= 60.16.100'),
  dependency('libavfilter', version: '>= 9.12.100'),
  dependency('libavcodec', version: '>= 60.31.102'),
  dependency('libavutil', version: '>= 58.29.100'),
  dependency('libswscale', version: '>= 7.5.100'),
  dependency('lcms2', version: '>= 2.13'),
]

vaapi_dep = dependency('libva', version: '>= 1.1.0', required: get_option('vaapi'))
if vaapi_dep.found()
  lib_deps += vaapi_dep
  add_project_arguments('-DHAVE_VAAPI_HWACCEL=1', language: 'c')
endif

if host_system == 'android'
  lib_deps += [
    cc.find_library('android'),
    cc.find_library('dl'),
    cc.find_library('mediandk'),
  ]
elif host_system == 'darwin'
  lib_deps += dependency('appleframeworks', modules: ['Accelerate', 'CoreFoundation', 'CoreGraphics', 'ImageIO'])
endif


#
# Library
#

inc_dir = include_directories(
  'src',
  'src/include',
  libnopeutil_dir / 'src',
)

lib_src = files(
  'src/api.c',
  'src/async.c',
  'src/decoder_ffmpeg.c',
  'src/decoders.c',
  'src/image.c',
  'src/log.c',
  'src/loop.c',
  'src/mod_decoding.c',
  'src/mod_demuxing.c',
  'src/mod_filtering.c',
  'src/msg.c',
  'src/utils.c',
)

foreach output : ['nopeutil_prefix.h', 'nopeutil_prefix.cfg']
  configure_file(
    input: libnopeutil_dir / 'scripts/prefix.py',
    output: output,
    command: [find_program('python3'), '@INPUT@', 'nmdi', '@OUTPUT@'],
  )
endforeach

libnopeutil_src = files(libnopeutil_dir / 'src/libnopeutil/thread.c')
lib_src += libnopeutil_src

if host_system in ['android', 'darwin']
  lib_src += files('src/platform_image.c')
endif

if host_system == 'android'
  lib_src += files(
    'src/android_asset.c',
    'src/decoder_mediacodec.c',
    'src/mediacodec.c',
    'src/platform_image_android.c',
  )
elif host_system == 'darwin'
  lib_src += files('src/platform_image_apple.c')
endif

lib_c_args = []
if get_option('default_library') == 'shared'
  lib_c_args += '-DBUILD_NOPE_MEDIA_SHARED_LIB'
else
  lib_c_args += '-DUSE_NOPE_MEDIA_STATIC_LIB'
endif

libnopemedia = library(
  'nopemedia',
  lib_src,
  dependencies: lib_deps,
  install: true,
  install_rpath: install_rpath,
  version: meson.project_version(),
  c_args: lib_c_args,
  gnu_symbol_visibility: 'hidden',
  include_directories: inc_dir,
)
subdir('src/include/nopemedia')

pkg = import('pkgconfig')
pkg_extra_cflags = []
if get_option('default_library') == 'static'
  pkg_extra_cflags += '-DUSE_NOPE_MEDIA_STATIC_LIB'
endif

pkg.generate(
  libnopemedia,
  name: 'libnopemedia',  # not specifying the name would fallback on "nopemedia.pc" instead of "libnopemedia.pc"
  description: 'nope.media library',
  extra_cflags: pkg_extra_cflags,
)


#
# Tests
#

if get_option('tests')
  xxhash_dep = dependency('libxxhash', version: '>= 0.8.3').partial_dependency(
    includes: true, compile_args: true)

  media = files('tests/media.mkv')
  image = files('tests/image.jpg')
  image_png = files('tests/image.png')
  image_alpha = files('tests/image_alpha.png')
  image_p3 = files('tests/image_p3.png')
  image_srgb = files('tests/image_srgb.jpg')
  image_unknown_color = files('tests/image_adobergb.png', 'tests/image_gamma17.png', 'tests/image_invalid_icc.png')
  image_sar = files('tests/image_sar.jpg')
  h264 = files('tests/h264.mp4')
  h264_sar = files('tests/h264_sar.mp4')
  h264_sar_container = files('tests/h264_sar_container.mp4')
  h264_open_gop = files('tests/h264_open_gop.mp4')
  h264_offset = files('tests/h264_offset.mkv')
  h264_no_editlist = files('tests/h264_no_editlist.mp4')
  h264_long_audio = files('tests/h264_long_audio.mp4')
  h264_vfr = files('tests/h264_vfr.mkv')
  hevc = files('tests/hevc.mp4')
  hevc_open_gop = files('tests/hevc_open_gop.mp4')
  hevc_ts = files('tests/hevc.ts')
  hevc_undecodable = files('tests/hevc_undecodable.mp4')
  hevc_open_gop_undecodable = files('tests/hevc_open_gop_undecodable.mp4')
  image_p3_icc_heic = files('tests/image_p3_icc.heic')
  image_p3_nclx_heic = files('tests/image_p3_nclx.heic')
  image_p3_nclx_avif = files('tests/image_p3_nclx.avif')
  image_adobergb_heic = files('tests/image_adobergb.heic')

  exe_names = [
    'audio',
    'audio_seek',
    'audio_start_end_time',
    'comb',
    'high_refresh_rate',
    'image',
    'image_decode',
    'image_platform_colors',
    'image_seek',
    'loop',
    'loop_audio_filters',
    'loop_bounds',
    'loop_filters',
    'loop_undecodable',
    'misc_events',
    'microseconds',
    'next_frame',
    'notavail_file',
    'sar',
    'seek',
    'seek_after_eos',
    'time_range',
  ]

  # Tests sharing playback helpers
  playback_tests = ['loop', 'loop_audio_filters', 'loop_filters', 'loop_undecodable', 'seek']

  executables = {}
  foreach exe_name : exe_names
    sources = files('tests/test_@0@.c'.format(exe_name))
    deps = lib_deps
    if exe_name in playback_tests
      sources += files('tests/playback_utils.c')
      deps += xxhash_dep
    endif
    exe = executable(
      'test_' + exe_name,
      sources,
      dependencies: deps,
      include_directories: inc_dir,
      link_with: libnopemedia,
      install: false,
      # pkg-config extra cflags don't apply to local executables, so we have to
      # transfer them manually. Alternatively, we could create a virtual
      # dependency and use it.
      # See https://github.com/mesonbuild/meson/issues/8082 for more information
      c_args: pkg_extra_cflags,
    )
    executables += {exe_name: exe}
  endforeach

  test('Image decode', executables['image_decode'], args: image_alpha + image_p3 + image_srgb + image_unknown_color)

  # The platform image decoder of Android keeps the colors of the file
  if host_system == 'android'
    test('Image platform colors (HEIF P3 ICC)', executables['image_platform_colors'],
         args: [image_p3_icc_heic, 'p3', 'srgb'])
    test('Image platform colors (HEIF P3 nclx)', executables['image_platform_colors'],
         args: [image_p3_nclx_heic, 'p3', 'srgb'])
    test('Image platform colors (AVIF P3 nclx)', executables['image_platform_colors'],
         args: [image_p3_nclx_avif, 'p3', 'srgb'])
    test('Image platform colors (HEIF Adobe RGB)', executables['image_platform_colors'],
         args: [image_adobergb_heic, 'unspecified', 'unspecified'])
  endif

  tests = {
    'Audio seek':                         {'test': 'audio_seek',        'args': [media]},
    'Audio':                              {'test': 'audio',             'args': [media]},
    'Audio start/end time':               {'test': 'audio_start_end_time', 'args': [media]},
    'Combination audio':                  {'test': 'comb',              'args': [media, 0b100.to_string()]},
    'Combination audio+end':              {'test': 'comb',              'args': [media, 0b110.to_string()]},
    'Combination audio+end+start':        {'test': 'comb',              'args': [media, 0b111.to_string()]},
    'Combination audio+start':            {'test': 'comb',              'args': [media, 0b101.to_string()]},
    'Combination video':                  {'test': 'comb',              'args': [media, 0b000.to_string()]},
    'Combination video+end':              {'test': 'comb',              'args': [media, 0b010.to_string()]},
    'Combination video+end+start':        {'test': 'comb',              'args': [media, 0b011.to_string()]},
    'Combination video+start':            {'test': 'comb',              'args': [media, 0b001.to_string()]},
    'File not available':                 {'test': 'notavail_file'},
    'High refresh rate':                  {'test': 'high_refresh_rate', 'args': [media]},
    'Image Seek':                         {'test': 'image_seek',        'args': [image]},
    'Image Seek PNG':                     {'test': 'image_seek',        'args': [image_png]},
    'Image':                              {'test': 'image',             'args': [image]},
    'Image PNG':                          {'test': 'image',             'args': [image_png]},
    'Loop audio':                         {'test': 'loop',              'args': [media, 'audio']},
    'Loop audio filters':                 {'test': 'loop_audio_filters', 'args': [media]},
    'Loop bounds':                        {'test': 'loop_bounds',       'args': [media]},
    'Loop filters':                       {'test': 'loop_filters',      'args': [h264], 'timeout': 30},
    'Loop H.264':                         {'test': 'loop',              'args': [h264, 'video']},
    'Loop H.264 long audio':              {'test': 'loop',              'args': [h264_long_audio, 'video']},
    'Loop H.264 no edit list':            {'test': 'loop',              'args': [h264_no_editlist, 'video']},
    'Loop H.264 offset':                  {'test': 'loop',              'args': [h264_offset, 'video']},
    'Loop H.264 open GOP':                {'test': 'loop',              'args': [h264_open_gop, 'video']},
    'Loop H.264 VFR':                     {'test': 'loop',              'args': [h264_vfr, 'video']},
    'Loop HEVC':                          {'test': 'loop',              'args': [hevc, 'video']},
    'Loop HEVC MPEG-TS':                  {'test': 'loop',              'args': [hevc_ts, 'video']},
    'Loop HEVC open GOP':                 {'test': 'loop',              'args': [hevc_open_gop, 'video']},
    'Loop media':                         {'test': 'loop',              'args': [media, 'media']},
    'Loop undecodable HEVC':              {'test': 'loop_undecodable',  'args': [hevc_undecodable], 'timeout': 30},
    'Loop undecodable HEVC open GOP':     {'test': 'loop_undecodable',  'args': [hevc_open_gop_undecodable], 'timeout': 30},
    'Microseconds':                       {'test': 'microseconds',      'args': [media]},
    'Misc events image':                  {'test': 'misc_events',       'args': [image]},
    'Misc events media':                  {'test': 'misc_events',       'args': [media]},
    'Next frame':                         {'test': 'next_frame',        'args': [media]},
    'SAR H.264':                          {'test': 'sar',               'args': [h264, '1', '1']},
    'SAR H.264 9:16':                     {'test': 'sar',               'args': [h264_sar, '9', '16']},
    'SAR H.264 9:16 container':           {'test': 'sar',               'args': [h264_sar_container, '9', '16']},
    'SAR Image':                          {'test': 'sar',               'args': [image_sar, '0', '1']},
    'SAR H.264 square filter':            {'test': 'sar',               'args': [h264_sar, '9', '16', 'setsar=1', '1', '1']},
    'SAR H.264 unknown filter':           {'test': 'sar',               'args': [h264_sar, '9', '16', 'setsar=0', '0', '1']},
    'SAR H.264 scale':                    {'test': 'sar',               'args': [h264_sar, '9', '16', 'scale=128:48', '9', '32']},
    'SAR H.264 transpose':                {'test': 'sar',               'args': [h264_sar, '9', '16', 'transpose=clock', '16', '9']},
    'SAR H.264 container transpose':      {'test': 'sar',               'args': [h264_sar_container, '9', '16', 'transpose=clock', '16', '9']},
    'Seek H.264':                         {'test': 'seek',              'args': [h264]},
    'Seek H.264 no edit list':            {'test': 'seek',              'args': [h264_no_editlist]},
    'Seek H.264 offset':                  {'test': 'seek',              'args': [h264_offset]},
    'Seek H.264 open GOP':                {'test': 'seek',              'args': [h264_open_gop]},
    'Seek HEVC':                          {'test': 'seek',              'args': [hevc]},
    'Seek HEVC MPEG-TS':                  {'test': 'seek',              'args': [hevc_ts]},
    'Seek HEVC open GOP':                 {'test': 'seek',              'args': [hevc_open_gop]},
    'Seek after EOS audio':               {'test': 'seek_after_eos',    'args': [media, 0b000.to_string()]},
    'Seek after EOS audio+end':           {'test': 'seek_after_eos',    'args': [media, 0b010.to_string()]},
    'Seek after EOS audio+end+start':     {'test': 'seek_after_eos',    'args': [media, 0b001.to_string()]},
    'Seek after EOS audio+start':         {'test': 'seek_after_eos',    'args': [media, 0b011.to_string()]},
    'Seek after EOS video':               {'test': 'seek_after_eos',    'args': [media, 0b100.to_string()]},
    'Seek after EOS video+end':           {'test': 'seek_after_eos',    'args': [media, 0b110.to_string()]},
    'Seek after EOS video+end+start':     {'test': 'seek_after_eos',    'args': [media, 0b101.to_string()]},
    'Seek after EOS video+start':         {'test': 'seek_after_eos',    'args': [media, 0b111.to_string()]},
    'Time range H.264':                   {'test': 'time_range',        'args': [h264]},
  }

  foreach use_pkt_duration : [0, 1]
    foreach test_name, test_data : tests
      test_exe = executables.get(test_data.get('test'))
      test_args = test_data.get('args', [])
      if use_pkt_duration == 1
        test_name += ' with packet duration'
        test_args += '1'
      endif
      test(test_name, test_exe, args: test_args, timeout: test_data.get('timeout', 60*60))
    endforeach
  endforeach

  aac_packet_test = executable(
    'test_aac_packet',
    'tests/test_aac_packet.c',
    dependencies: lib_deps,
    include_directories: inc_dir,
  )
  test('AAC packet end marker', aac_packet_test)
endif
