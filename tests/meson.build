project('ngl-tests', meson_version: '>= 0.56.0')

ngl_test = find_program('ngl-test')
ngl_probe = find_program('ngl-probe')

backends = []
probe_output = run_command(ngl_probe, check: true).stdout()
message('ngl-probe:\n' + probe_output)
foreach line : probe_output.split('\n')
  if line.startswith('- ')
    backends += line.substring(2, -1)
  endif
endforeach

report_dir = meson.project_build_root() / 'report'

summary(
  {
    'report': report_dir,
    'backends': backends,
  },
  list_sep: ',',
  section: 'General',
)

foreach backend : backends
  cap_cmd = [ngl_probe, '-l', 'quiet', '-b', backend, '--cap']
  # ngl-probe may display garbage on stdout: typically Mesa does this on
  # offscreen at initialization, this is why we have .split()[-1] to read the
  # last word in the output.
  has_compute            = run_command(cap_cmd + ['compute'], check: true).stdout().split()[-1].to_int() == 1 ? true : false
  has_ds_resolve         = run_command(cap_cmd + ['depth_stencil_resolve'], check: true).stdout().split()[-1].to_int() == 1 ? true : false
  max_color_attachments  = run_command(cap_cmd + ['max_color_attachments'], check: true).stdout().split()[-1].to_int()
  max_samples            = run_command(cap_cmd + ['max_samples'], check: true).stdout().split()[-1].to_int()
  has_text_libraries     = run_command(cap_cmd + ['text_libraries'], check: true).stdout().split()[-1].to_int() == 1 ? true : false

  message('Backend: ' + backend)
  message('- Compute: @0@'.format(has_compute))
  message('- Max color attachments: @0@'.format(max_color_attachments))
  message('- Max samples: @0@'.format(max_samples))

  tests_anim = [
    'forward_api',
    'forward_float',
    'forward_vec2',
    'forward_vec3',
    'forward_vec4',
    'forward_quat',
    'derivative_api',
    'velocity_float',
    'velocity_vec2',
    'velocity_vec3',
    'velocity_vec4',
    'resolution_api',
  ]

  tests_api = [
    'texture_render_once_per_draw',
    '2d_clip_layer_mask',
    '2d_effect_crop',
    '2d_mask_children',
    'animation_keyframes_unordered',
    'animation_keyframes_editing_order',
    'animation_keyframes_editing_live',
    'animation_keyframes_empty',
    'text2d_effect_animations',
    'timerange_inverted',
    'timerange_once_reentry',
    'timerange_loop_prefetch',
    'media_loop_range',
    'media_remap_change',
    'media_missing',
    'paint_fill_and_stroke_shared',
    'paint_fill_and_stroke_resource_clash',
    'custompaint_texture',
    'animation_evaluate_edits',
    'animation_live_timestamps',
    'backend',
    'debug',
    'reconfigure',
    'reconfigure_clearcolor',
    'reconfigure_fail',
    'resize',
    'resize_rejected_with_capture_buffer',
    'capture_buffer',
    'ctx_ownership',
    'ctx_reentry_during_traversal',
    'range_edits_during_callbacks',
    'capture_buffer_rejected_lifetime',
    'scene_context_transfer',
    'scene_lifetime',
    'scene_mutate',
    'scene_incomplete_node',
    'scene_ownership',
    'scene_resilience',
    'scene_files',
    'scene_files_during_callbacks',
    'scene_live_edits',
    'capture_buffer_lifetime',
    'hud',
    'hud_csv',
    'text_live_change',
    'media_sharing_failure',
    'media_nonblocking',
    'denied_node_live_change',
    'livectls',
    'reset_scene',
    'rejected_request_keeps_the_context',
    'backend_config',
    'shader_init_fail',
    'trf_seek',
    'trf_seek_keep_alive',
    'dot',
    'probing',
    'get_backend',
    'viewport',
    'node_duplicate',
    'node_duplicate_resources',
    'scene_duplicate',
    'scene_duplicate_with_ctx',
    'transform_chain_check',
    'update_with_timeranges',
    'bounding_box_before_draw',
    'bounding_box',
    'bounding_box_drawrect2d',
    'bounding_box_timerangefilter2d',
    'bounding_box_offscreen_canvas',
    'bounding_box_multiple_children',
    'bounding_box_intersection',
    'bounding_box_intersection_after_scene_reset',
    'bounding_box_rotation',
    'bounding_box_intersection_rotated',
    'bounding_box_drawpath2d',
    'transform_matrix',
    'transform_matrix_nested',
    'transform_matrix_rotation_stability',
    'global_transform_getters',
    'param_get',
  ]
  if has_text_libraries
    tests_api += [
      'text_live_change_with_font',
      'text_font_loading',
      'text_font_scale',
      'text_font_units',
      'text_font_fallback_units',
      'text_font_collection',
    ]
  endif

  tests_blending = [
    'all_diamond',
    'all_timed_diamond',
    'none',
    'multiply',
    'screen',
    'darken',
    'lighten',
  ]

  tests_blur = [
    'gaussian',
    'fast_gaussian',
    'hexagonal',
    'hexagonal_with_map',
  ]

  tests_color = [
    'anim_srgb',
    'anim_hsl',
    'anim_hsv',
    'anim_srgb_black_to_white',
    'negative_values_srgb',
    'static_srgb',
    'static_hsl',
    'static_hsv',
  ]

  tests_compositing = [
    'src_over',
    'dst_over',
    'src_out',
    'dst_out',
    'src_in',
    'dst_in',
    'src_atop',
    'dst_atop',
    'xor',
  ]

  tests_compute = []
  if has_compute
    tests_compute += [
      'animation',
      'histogram',
      'image_load_store',
      'image_2d_array_load_store',
      'image_3d_load_store',
      'image_cube_load_store',
      'particles',
    ]
  endif

  uniform_names = [
    'single_bool',
    'single_float',
    'single_int',
    'single_ivec2',
    'single_ivec3',
    'single_ivec4',
    'single_mat4',
    'single_quat_mat4',
    'single_quat_vec4',
    'single_uint',
    'single_uvec2',
    'single_uvec3',
    'single_uvec4',
    'single_vec2',
    'single_vec3',
    'single_vec4',
    'animated_quat_mat4',
    'animated_quat_vec4',
    'array_float',
    'array_vec2',
    'array_vec3',
    'array_vec4',
  ]

  block_names = uniform_names + [
    'animated_buffer_float',
    'animated_buffer_vec2',
    'animated_buffer_vec3',
    'animated_buffer_vec4',
    'array_int',
    'array_ivec2',
    'array_ivec3',
    'array_ivec4',
    'array_mat4',
  ]

  tests_data = [
    'noise_time',
    'noise_wiggle',
    'eval',
  ]
  foreach test_name : uniform_names
    tests_data += test_name + '_uniform'
  endforeach

  tests_data += 'mat_iovars'
  tests_data += 'integer_iovars'

  tests_data += [
    'streamed_vec4',
    'streamed_vec4_time_anim',
    'streamed_buffer_vec4',
    'streamed_buffer_vec4_time_anim',
    'vertex_and_fragment_blocks',
  ]
  foreach test_name : block_names
    tests_data += test_name + '_std140'
  endforeach
  if has_compute
    tests_data += 'vertex_and_fragment_blocks_std430'
    foreach test_name : block_names
      tests_data += test_name + '_std430'
    endforeach
  endif

  tests_depth_stencil = [
    'depth',
    'stencil',
  ]

  tests_filter = [
    'alpha',
    'composition_alpha',
    'composition_colors',
    'colormap',
    'contrast',
    'exposure',
    'gamma_correct',
    'inversealpha',
    'opacity',
    'opacity_texture_alpha',
    'selector_light',
    'selector_chroma',
    'selector_hue',
    'saturation',
  ]

  live_names = [
    'single_bool',
    'single_color',
    'single_float',
    'single_int',
    'single_mat4',
    'single_quat_mat4',
    'single_quat_vec4',
    'single_vec2',
    'single_vec3',
    'single_vec4',
    'trf_single_mat4',
  ]

  tests_live = [
    'group_reorder',
    'group_add_remove',
    'group_reparent',
    'effect2d_reparent',
    'offscreencanvas2d_resize',
    'media_change',
    'timerangefilter_update',
  ]
  if has_text_libraries
    tests_live += 'text_change'
  endif
  foreach test_name : live_names
    tests_live += test_name + '_uniform'
  endforeach
  tests_live += 'shared_uniform'
  foreach test_name : live_names
    tests_live += test_name + '_std140'
  endforeach
  tests_live += 'shared_uniform_std140'
  if has_compute
    foreach test_name : live_names
      tests_live += test_name + '_std430'
    endforeach
    tests_live += 'shared_uniform_std430'
  endif

  tests_media = [
    'anamorphic',
    'anamorphic_rotated',
    'clamp',
    'exposed_time',
    'flat_remap',
    'hdr',
    'image_icc',
    'phases_display',
    'queue',
    'timeranges_rtt',
  ]

  tests_path = [
    'shape_0',
    'shape_1',
    'shape_2',
    'shape_3',
    'shape_4',
    'shape_5',
    'shape_6',
    'shape_7',
    'shape_8',
    'parabola',
    'flip_t',
    'pie_slice',
    'overlap_add',
    'overlap_xor',
    'open_and_effects',
  ]

  tests_py_bindings = [
    'duplicate_release',
    'allow_node',
    'dict',
    'f64s',
    'flags',
    'no_param',
    'nodes',
    'rational',
    'u32s',
    'wrong_param',
    'scene_uninitialized',
    'evaluate_failure',
  ]

  tests_velocity = [
    'circle_distort_2d',
    'circle_distort_3d',
    'triangle_rotate',
  ]

  tests_rtt = [
    'load_attachment',
    'load_attachment_implicit',
    'load_attachment_nested',
    'load_attachment_nested_implicit',
    'depth',
    'depth_stencil',
    'depth_stencil_resizable',
    'depth_implicit',
    'depth_stencil_implicit',
    'depth_stencil_implicit_resizable',
    'depth_texture',
    'depth_stencil_texture',
    'depth_stencil_texture_resizable',
    'mipmap',
    'mipmap_resizable',
    'sample_depth',
    'clear_attachment_with_timeranges',
    'resizable_with_timeranges',
    'resizable_with_timeranges_implicit',
    'srgb',
  ]

  if max_samples >= 4
    tests_rtt += [
      'load_attachment_msaa',
      'load_attachment_msaa_implicit',
      'load_attachment_nested_msaa',
      'load_attachment_nested_msaa_implicit',
      'depth_msaa',
      'depth_stencil_msaa',
      'depth_stencil_msaa_resizable',
    ]

    if has_ds_resolve
      tests_rtt += [
        'depth_texture_msaa',
        'depth_stencil_texture_msaa',
        'depth_stencil_texture_msaa_resizable',
        'sample_depth_msaa',
    ]
    endif
  endif

  tests_scope = []
  if has_compute
    tests_scope += [
      'colorstats',
      'draw_histogram_luma_only',
      'draw_histogram_mixed',
      'draw_histogram_parade',
      'draw_waveform_luma_only',
      'draw_waveform_mixed',
      'draw_waveform_parade',
      'rtt',
    ]
  endif

  tests_shape = [
    'precision_iovar',
    'triangle',
    'triangle_cull_back',
    'triangle_cull_front',
    'quad',
    'quad_cull_back',
    'quad_cull_front',
    'circle',
    'circle_cull_back',
    'circle_cull_front',
    # 'diamond_colormask',    # disabled: requires DAG (shared draw nodes)
    'geometry',
    'geometry_normals',
    'geometry_indices',
    'geometry_normals_indices',
    'geometry_with_drawother',
    'morphing',
    'cropboard',
    'cropboard_indices',
    'triangles_mat4_attribute',
  ]

  if max_samples >= 4
    tests_shape += [
      'triangle_msaa',
    ]
  endif

  tests_text = [
    'colors',
    'align_cc',
    'align_cr',
    'align_cl',
    'align_bc',
    'align_br',
    'align_bl',
    'align_tc',
    'align_tr',
    'align_tl',
    'vertical_rl',
    'vertical_lr',
    'fixed',
    'animated',
    'animated_fixed',
  ]
  if has_text_libraries
    tests_text += [
      'arabic_shaping',
      'bidi_arabic_english',
      'vertical_japanese',
    ]
  endif

  tests_texteffect = [
    'color',
    'opacity',
    'transform',
    'scale',
    'rotate',
    'box_anchor',
    'vp_anchor',
    'chars_space_nospace',
    'blur',
    'blur_outline',
    'glow',
    'glow_outline',
    'outline_pos',
  ]

  tests_texture = [
    'clear_and_scissor',
    'data',
    'data_animated',
    'data_seek_timeranges',
    'data_unaligned_row',
    'displacement',
    'mipmap',
    'scissor',
    '2d_array',
    '2d_array_mipmap',
    '3d',
    'cubemap',
    'cubemap_mipmap',
    'reframing',
    'reframing_wrap_discard',
    'masking',
  ]

  if max_color_attachments >= 4
    tests_texture += '2d_array_from_mrt'
    if max_samples >= 4
      # Resolving MSAA attachments to array of 2D textures does not work due to driver issues
      # See: https://gitlab.freedesktop.org/mesa/mesa/-/merge_requests/22924
      # tests_texture += '2d_array_from_mrt_msaa'
    endif
  endif

  if max_color_attachments >= 4
    tests_texture += '3d_from_mrt'
    if max_samples >= 4
      # Resolving MSAA attachments to 3D textures does not work due to driver issues
      # See: https://gitlab.freedesktop.org/mesa/mesa/-/merge_requests/22924
      # tests_texture += '3d_from_mrt_msaa'
    endif
  endif

  if max_color_attachments >= 4
    tests_texture += 'cubemap_from_mrt_2_pass'
    if max_samples >= 4
      # Resolving MSAA attachments to cube maps does not work due to driver issues
      # See: https://gitlab.freedesktop.org/mesa/mesa/-/merge_requests/22924
      # tests_texture += 'cubemap_from_mrt_2_pass_msaa'
    endif
  endif
  if max_color_attachments >= 6
    tests_texture += 'cubemap_from_mrt'
    if max_samples >= 4
      # Resolving MSAA attachments to cube maps does not work due to driver issues
      # See: https://gitlab.freedesktop.org/mesa/mesa/-/merge_requests/22924
      # tests_texture += 'cubemap_from_mrt_msaa'
    endif
  endif

  tests_transform = [
    'animated_camera',
    'eye_camera',
    'matrix',
    'translate',
    'translate_animated',
    'scale',
    'scale_animated',
    'scale_anchor',
    'scale_anchor_animated',
    'skew',
    'skew_animated',
    'rotate',
    'rotate_anchor',
    'rotate_quat',
    'rotate_quat_anchor',
    'rotate_quat_animated',
    'path',
    'smoothpath',
    'shared_anim',
  ]

  tests_userlive = [
    'select',
    'switch',
  ]

  tests_coords2d = [
    'paint_inputs',
    'paint_sampling',
    'effect_inputs',
    'effect_sampling',
    'layers_sampling',
  ]

  tests_layers2d = [
    'mask',
    'mask_invert',
    'layer_clip',
  ]

  tests_drawpath2d = [
    'shapes',
    'fill_rules',
    'stroke_caps_joins',
    'stroke_alignment',
    'paints',
    'animated',
    'transform_clip',
    'dense',
    'supersample',
    'gradients',
    'trim',
    'dash',
    'follow',
    'morph',
    'squashed',
    'squashed_rotated',
  ]

  tests_text2d = [
    'fill_stroke',
    'layout',
    'supersample',
    'scripts',
    'spacing',
    'paints',
    'animated',
    'transform_clip',
    'emoji',
    'emoji_colr',
    'emoji_colr_foreground',
    'emoji_sbix',
    'effect_targets',
    'effect_timing',
    'effect_line_height',
    'shadow',
    'effect_clip_feather',
    'effect_gather',
    'effect_padding',
    'effect_shuffle',
    'backgrounds',
    'line_ends',
    'path',
    'path_animated',
    'path_spacing',
    'path_background',
    'path_background_effects',
    'letter_spacing_mode',
    'effect_colors',
    'effect_colors_background',
    'effect_colors_foreground',
    'effect_colors_live',
    'effect_part_starts',
    'effect_part_starts_live',
    'effect_word_delays_live',
    'effect_parts',
    'effect_parts_live',
    'effect_blur',
    'effect_blur_animated',
    'effect_blur_background',
    'effect_squashed_background',
    'effect_blur_stroke',
  ]

  tests_textpath2d = [
    'stroke',
    'trim',
    'dash',
    'morph',
    'fill',
  ]

  tests_drawrect2d = [
    'animated_trs',
    'animated_content',
    'animated_rect',
    'color_paint',
    'gradient_paint',
    'gradient_paint_diagonal',
    'gradient_paint_ellipse',
    'gradient4_paint',
    'noise_paint',
    'stroke_inside_corner',
    'stroke_center_corner',
    'stroke_outside_corner',
    'stroke_inside',
    'stroke_center',
    'stroke_outside',
    'stroke_gradient',
    'stroke_gradient4',
    'corner_radius',
    'corner_radius_stroke',
    'blur',
    'blur_gradient',
    'animated_blur',
    'opacity',
    'clip_rect',
    'clip_rounded',
    'content_zoom',
    'content_translate',
    'translate',
    'scale',
    'rotate',
    'scaled_axes',
    'animated_opacity',
    'group',
    'blending_src_over',
    'texture_paint_none',
    'texture_paint_fit',
    'texture_paint_fill',
    'texture_paint_wrap_discard',
    'texture_paint_fit_translate',
    'texture_paint_fill_zoom',
    'custom_checkerboard',
    'custom_radial_gradient',
    'custom_wave',
    'custom_vignette',
    'custom_texture',
    'custom_block',
    'custom_fill_and_stroke',
    'custom_shared_fill_and_stroke',
    'custom_mrt',
    'canvas_multiple_children',
    'canvas_viewport_size',
    'group2d_translate',
    'group2d_rotate',
    'group2d_scale',
    'group2d_nested',
    'group2d_multiple_children',
    'group2d_opacity',
    'group2d_opacity_nested',
    'group2d_clip_rect',
    'group2d_clip_rect_rotate',
    'group2d_clip_rect_nested',
    'group2d_clip_rounded',
    'group2d_clip_rounded_rotate',
    'group2d_clip_animated',
    'canvas_as_texture',
    'fill_stroke_opacity',
    'content_orientation_fill',
    'content_orientation_fit',
    'offscreen_canvas_target_size',
  ]

  tests_effect2d = [
    'passthrough',
    'uncropped',
    'opacity',
    'visible_false',
    'grayscale',
    'invert',
    'enabled',
    'timed_shaders',
    'bounds_rect',
    'bounds_rect_zero',
    'bounds_live',
    'enabled_shaders',
    'shader_passthrough_entry',
    'shader_premultiplied_passthrough',
    'nested_in_group2d',
    'nested_transform_bounds',
    'resource_scene_texture',
    'blur',
    'blurred',
    'blurred_speed',
    'blurred_zoomed_out',
    'offscreen_canvas_density',
    'offscreen_canvas_isolates_transform',
    'large_margin',
    'large_margin_speed',
  ]

  tests_noise = [
    'blocky',
    'perlin',
  ]

  tests = {
    'api':           {'tests': tests_api, 'has_refs': false},
    'anim':          {'tests': tests_anim},
    'blur':          {'tests': tests_blur},
    'blending':      {'tests': tests_blending},
    'color':         {'tests': tests_color},
    'compositing':   {'tests': tests_compositing},
    'compute':       {'tests': tests_compute},
    'coords2d':      {'tests': tests_coords2d},
    'data':          {'tests': tests_data},
    'depth_stencil': {'tests': tests_depth_stencil},
    'drawpath2d':    {'tests': tests_drawpath2d},
    'drawrect2d':    {'tests': tests_drawrect2d},
    'effect2d':      {'tests': tests_effect2d},
    'filter':        {'tests': tests_filter},
    'layers2d':      {'tests': tests_layers2d},
    'live':          {'tests': tests_live},
    'media':         {'tests': tests_media},
    'noise':         {'tests': tests_noise},
    'path':          {'tests': tests_path},
    'py_bindings':   {'tests': tests_py_bindings, 'has_refs': false},
    'velocity':      {'tests': tests_velocity},
    'rtt':           {'tests': tests_rtt},
    'scope':         {'tests': tests_scope},
    'shape':         {'tests': tests_shape},
    'text':          {'tests': tests_text},
    'text2d':        {'tests': tests_text2d},
    'texteffect':    {'tests': tests_texteffect},
    'textpath2d':    {'tests': tests_textpath2d},
    'texture':       {'tests': tests_texture},
    'transform':     {'tests': tests_transform},
    'userlive':      {'tests': tests_userlive},
  }

  env = ['BACKEND=' + backend, 'REPORT_DIR=' + report_dir]

  foreach category, test_specs : tests
    test_names = test_specs.get('tests')
    has_refs = test_specs.get('has_refs', true)
    depends = test_specs.get('depends', [])

    foreach test_name : test_names
      func_name = '@0@_@1@'.format(category, test_name)

      args = [files(category + '.py'), func_name]
      if has_refs
        # We don't use files() here because the file may not exist yet (in case
        # we just added the test and want to generate it)
        args += meson.current_source_dir() / 'refs/@0@.ref'.format(func_name)
      endif

      test(
        test_name,
        ngl_test,
        args: args,
        env: env,
        depends: depends,
        suite: [backend, category],
      )
    endforeach
  endforeach
endforeach


# Print report file once all the tests have finished (this is achieved by
# setting `priority` and  `is_parallel`)
test(
  report_dir,
  find_program('python3'),
  args: [files('report_summary.py')],
  env: ['REPORT_DIR=' + report_dir],
  is_parallel: false,
  priority: -1000,
  suite: ['report'],
)
