# Changelog
All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/).

This project adheres to a flavor of [Calendar Versioning](https://calver.org/)
for the global releases (`YYYY.MINOR`), and to [Semantic
Versioning](https://semver.org/spec/v2.0.0.html) for `libnopegl`,
`libnopemedia`, `libnopegpu` and `libnopeaudio`.

## [Unreleased]

### Changed
- `nau_player_get_volume()` can now be called from any thread

## [2026.12 / libnopegl 0.23.0 / libnopemedia 16.0.0 / libnopegpu 0.4.0 / libnopeaudio 0.2.0][2026.12] - 2026-12-17

### Added
- `Effect2D.direct_passthrough` to draw the children directly in the parent
  render target while no shader is active, without the offscreen pass
- `Mask2D.invert` to invert masking (e.g. use (1.0 - channel) as coverage)
- `GradientPaint` ellipse mode with a configurable center and horizontal and
  vertical radii

## [2026.11 / libnopegl 0.22.0 / libnopemedia 16.0.0 / libnopegpu 0.4.0 / libnopeaudio 0.2.0][2026.11] - 2026-12-15

### Added
- `nmd_info.sample_aspect_ratio` and `nmd_frame.sample_aspect_ratio` to report
  video pixel aspect ratios before and after filtering
- `Effect2D.crop` to disable canvas cropping for shaders that sample children
  outside the canvas
- HEIF and AVIF decoding using platform decoders (Android 11+, macOS, iOS)
- Support for RGB matrix-shaper ICC profiles in `libnopegl` with `lcms2`
- Synchronous image decoding, encoding, and resizing APIs
- `ngl_config.media_nonblocking` to enable non-blocking media updates when
  supported, and `ngl_needs_redraw()` to check for pending updates

### Changed
- `libnopemedia` now decodes still images on one thread instead of four
- `libnopemedia` applies the orientation of still images before user
  filters and reports the oriented dimensions. EXIF orientation in PNG
  and WebP images requires FFmpeg 8.1 or later
- `libnopegl` converts wide-gamut still images to sRGB in linear light
  when uploading the texture

### Removed
- `RenderToTexture.forward_transforms` and `Texture2D.forward_transforms`
  parameters

### Fixed
- Incorrect proportions when displaying videos with non-square pixels
- `libnopemedia` decodes AAC streams with object type 0 as AAC LC on Android
- `libnopemedia` avoids Android AAC decoder failures and hangs on zero-filled
  packets
- `libnopeaudio` keeps the decoded audio for the next loop pass when the current
  pass ends up to 500 ms before the loop end, rendering the gap as silence

## [2026.10 / libnopegl 0.21.0 / libnopemedia 15.0.1 / libnopegpu 0.3.0 / libnopeaudio 0.1.0][2026.10] - 2026-12-01

### Added
- `ngpu_texture_gl_acquire_external()` to wait for the producer of an imported
  `AHardwareBuffer` texture before using it

### Changed
- `ngpu_texture_vk_acquire_external()` now take a new argument
  `acquire_fence_fd` to wait for the producer of an imported `AHardwareBuffer`
  texture before using it
- `ngpu_texture_vk_acquire_external()` can now be called outside of a render
  pass
- `CustomTexture` and `NGLAndroidCanvas` now cache imported `AHardwareBuffer`
  textures for faster reuse

### Fixed
- Fence synchronization and external memory import not working on devices
  running Android < 11
- OpenGL ES errors caused by invalid surface dimensions when an Android window
  loses its consumer

## [2026.9 / libnopegl 0.20.0 / libnopemedia 15.0.0 / libnopegpu 0.2.0 / libnopeaudio 0.1.0][2026.9] - 2026-11-27

### Added
- `NGLAndroidCanvas` support for software rendering on Android 14 and later
  with `Rasterizer.Software`

### Changed
- If no size is requested, the Vulkan swapchain now uses the surface size when
  available

### Fixed
- Crash affecting `OffscreenCanvas2D`, `RenderToTexture` and `Texture2D` when
  rendering to a resizable texture with a viewport less than one pixel wide or
  high
- OpenGL ES context creation failing on the Android emulator
- `NGLAndroidCanvas` buffers being reused while still being read by the GPU

## [2026.8 / libnopegl 0.19.1 / libnopemedia 15.0.0 / libnopegpu 0.1.1 / libnopeaudio 0.1.0][2026.8] - 2026-11-20

### Fixed
- Crash of the Android emulator when rendering with its default OpenGL ES
  driver
- Vulkan initialization failing with `set_surface_pts` enabled on some Android
  devices, including the Android emulator

## [2026.7 / libnopegl 0.19.0 / libnopemedia 15.0.0 / libnopegpu 0.1.0 / libnopeaudio 0.1.0][2026.7] - 2026-11-18

### Added
- `NGLContext.version`, `versionMajor`, `versionMinor` and `versionMicro` to
  get the `libnopegl` version from the Android bindings
- `libnopemedia` support for Android assets (`file:///android_asset/<path>`)
- `libnopeaudio`, an audio engine for real-time playback and offline export

### Changed
- `libnopemd` headers are now located in the nopemd sub directory. Users
  must now use `#include <nopemd/nopemd.h>` instead of `#include <nopemd.h>`
- `libnopemd` is renamed to `libnopemedia` which includes: the library,
  pkg-config package, headers (`#include <nopemedia/nopemedia.h>`), node
  parameters and Android package
- `libngpu` is renamed to `libnopegpu` which includes: the library,
  pkg-config package and headers (`#include <nopegpu/nopegpu.h>`)
- Videos without color space information, up to the PAL/NTSC resolutions, are
  now converted with the BT.601 color matrix instead of BT.709 (as it is done
  on Android)

### Fixed
- `libnopemd` filters such as `dynaudnorm` not working with media (WAVE, AIFF)
  that do not specify their channel layout
- Incorrect or missing video frames with ANGLE's Vulkan backend on Samsung
  Xclipse GPUs
- `libnopemedia` `nmd_get_next_frame()` restarting decoding from the beginning
  instead of the position requested by `nmd_seek()` after EOF
- `libnopemedia` playing audio too early after a seek into an audio gap, or at
  the start of a loop repetition

## [2026.6 / libnopegl 0.18.0][2026.6] - 2026-11-06
### Added
- The Android package exports FFmpeg and nope.media through Prefab (`nopegl`),
  so other native modules can use the bundled headers and libraries
- `libnopemd` builtin MediaCodec decoder with failure recovery and software
  fallback
- `nmd_set_seek_callback()` to receive the seek events of a `libnopemd` player
- `nmd_set_loop_range()` to prepare frames for the next loop repetition in advance
- `nmd_set_time_range()` to change the playback range without reopening the media
- `ngl_set_loop_range()` to prepare resources and media frames before playback
  loops back
- `libnopemd` now exposes the media HDR static metadata and ICC profile

### Removed
- OpenGL/ES backend support on macOS, iOS and Windows
- Support for OpenGL < 4.5 (OpenGL ES 3.0 is still supported)
- Support for Android < 10

### Changed
- Vulkan is now the default backend on macOS, iOS and Windows
- nope.media is now part of the project as `libnopemd` (LGPL 2.1 or later)
- Frames produced by the MediaCodec decoder now expose an `AImage` instead of
  an `AVMediaCodecBuffer` and are released with `nmd_mc_frame_releasep()`
  (which replaces `nmd_mc_frame_render_and_releasep()`). Providing an output
  surface to the decoder through the `opaque` option is no longer supported.
- `libnopemd` decodes AAC with the in-process platform decoder of Android 17
   and later, without a call to the codec process for each buffer
- `libnopemd` preserves audio filter state across loop repetitions, reducing
  decoding bursts and audio playback stalls caused by refilling filter buffers
  at each loop boundary
- The PQ->SDR conversion now use the HDR static metadata to map the luminance
  range
- HDR->SDR tonemapping is no longer limited to BT.2020 (NCL) content

### Fixed
- Incorrect `ColorStats` histograms with OpenGL ES on Mali GPUs
- Incorrect `libnopemd` seeks within open GOPs and MPEG-TS streams
- `libnopemd` not discarding pending seek requests on `nmd_stop()`, causing
  invalid frames to be returned when requesting frame at t=0
- `libnopemd` returning incorrect frames for requested times that are before
  the current seek target
- `libnopemd` keeping a stale frame when seeking before the first timestamp of
  the stream
- `libnopemd` MediaCodec decoders falling back on software when concurrent
  starts exceed the hardware budget, even when there is room for some of them
- `TimeRangeFilter` and `TimeRangeFilter2D` once ranges (`render_time`) not
  updating their child on reentry
- Assertion failure or unintended closing of the previous sub-path when
  closing a sub-path without segments
- Infinite loop when parsing an SVG path containing a close command with
  arguments
- SVG path commands with missing coordinates being accepted
- `libnopemd` memory leak when the filter graph failed to initialize
- `libnopemd` crash when the filter graph failed to initialize
- `libnopemd` crash on audio texture allocation failure
- `libnopemd` hang when a loop pass produced no frame
- Incorrect colors when displaying media with RGB primaries other than BT.709
  (e.g. Display P3, BT.601, BT.2020 SDR)
- Incorrect colors when displaying media with a bit-depth other than 8-bit
  (e.g. 10-bit, 12-bit, 16-bit)
- Incorrect colors when displaying HDR media due to the final BT.2020->BT.709
  conversion being applied on the encoded signal instead of the linear one
- Incorrect colors when displaying HDR media due to the luma correction applied
  on the unnormalized color difference in our BT.2446 method A implementation
- Incorrect colors when displaying HDR media due to out of range pixel values
  not being handled
- Media with a bit-depth other than 8-bit failing to display on OpenGLES 3.0
  and WebGL2 (due to lack of 16-bit normalized textures support)

## [2026.5 / libnopegl 0.17.0][2026.5] - 2026-10-18
### Added
- `ngpu_fence_export_sync_file()` to export a fence as a sync file descriptor
  for external GPU synchronization
- `ngpu_texture_vk_release_external()` and `ngpu_texture_vk_acquire_external()`
  to transfer ownership of imported `AHardwareBuffer` textures to and from
  their producer
- BGRA texture sampling with OpenGL ES

### Changed
- `ngpu_ctx_end_update()` has a new `signal_fencep` argument to retrieve a fence
  signaled when the update commands complete; use `NULL` if no fence is needed
- MediaCodec now reuses imported textures
- The Vulkan backend now aborts on memory allocation failures when tracking
  command buffer resources or submitting commands
- Texture uploads now fail if the texture is used by commands that have not
  been submitted yet
- NGPU now rejects buffers without GPU usage and OpenGL textures whose
  format does not support the requested usage
- OpenGL ES texture readback is now limited to formats whose readback is
  guaranteed by OpenGL ES
- The Vulkan backend now uses `VK_EXT_metal_surface` on macOS and iOS instead
  of the deprecated MoltenVK surface extensions
- The Vulkan backend now also enumerates portability drivers such as MoltenVK

### Fixed
- MediaCodec buffers reused by the decoder while still being read by the GPU
- Imported `AHardwareBuffer` textures losing their content or being released
  while still in use with Vulkan
- Incorrect path and `HexagonalBlur` rendering on OpenGL ES devices without
  32-bit float linear filtering support
- Slow Vulkan context creation after destroying the last context, caused by
  repeated glslang initialization
- Vulkan errors and geometry initialization failures not always reported to
  the caller
- Potential hangs when destroying the job queue and crashes when waiting for
  jobs to complete
- OpenGL texture readback writing past the end of the user buffer when the row
  size is not a multiple of 4
- Vulkan texture layout not restored after readback
- Texture uploads skipping layers or using the wrong data when `base_layer`
  is not zero, with OpenGL cube maps and Vulkan
- Mipmapped textures missing their smallest level
- Incorrect texture format capabilities reported with OpenGL and OpenGL ES
- Incorrect handling of depth/stencil and stencil-only textures with Vulkan
- Vulkan image views created for textures without sampled or storage usage
- `X8_D24_UNORM_PACK32` incorrectly reported as a stencil format
- Assertion when querying unsupported OpenGL texture formats
- Missing `R64_SINT` format support with Vulkan
- Missing sRGB format sizes and incorrect sRGB texture uploads with OpenGL
- OpenGL texture cleanup closing standard input after an initialization failure
  on Linux and Android
- Out-of-bounds read when checking the OpenGL `invalidate_subdata` extensions
- Unterminated block comments incorrectly parsed inside shader texture helpers
- `ngl_texvideo()` evaluating texture coordinates more than once when sampling
  images with multiple planes
- Vulkan context creation failing on iOS when the window is a `CAMetalLayer`
- VideoToolbox frames not displayed on iOS with OpenGL ES and Vulkan
- Memory leak when displaying VideoToolbox frames with Vulkan on macOS
- Crash when releasing a media after a failed VideoToolbox frame import with
  Vulkan on macOS and iOS

## [2026.4 / libnopegl 0.16.0][2026.4] - 2026-10-13
### Added
- `ngl_config_gl.shared_context`, specified through `ngl_config.backend_config`,
  to share OpenGL objects with an application context
- `ngpu_ctx_params_gl.shared_context` to share OpenGL objects between libngpu
  and an application context
- `ngpu_texture_gl_get_name()` and `ngpu_texture_gl_get_target()` to access
  OpenGL textures, and `ngpu_fence_gl_get_sync()` and
  `ngpu_fence_gl_create_from_sync()` to synchronize access from application
  OpenGL code
- `ngl_node_is_shareable()` to query is a node can be shared within a graph
- `ngl_node_release_detached_resources()` to release resources held by a
  specific detached subtree
- Live editing of node-list based parameters
- `ngl_node_reparent_child()` to reparent a node from one container to another
- `ngl_node_param_insert_nodes()` and `ngl_node_param_move_nodes()` to
  insert/move nodes by index
- `ngl_FragmentInput`, `ngl_content_uv()`, and the `<key>_coord()` and
  `<key>_sample()` texture helpers for custom paints and effects
- `Clip2D` node for transformed, nested rounded-rectangle clipping in a 2D
  hierarchy
- `Layer2D` node to composite a 2D subgraph as an isolated layer
- `Mask2D` node to mask a 2D subgraph with a `Texture2D` or `CustomTexture`,
  using its alpha, luminance, red, green, or blue channel, over the children
  bounds or a given `mask_rect`, or with a 2D subgraph drawn in the same space
  as the children (`mask_children`)
- `CustomPaint.texture` to specify the paint node’s main texture, exposed as
  `ngl_texture` with the same helpers as `TexturePaint`: `ngl_texture_uv()`,
  `ngl_texture_coord()`, and `ngl_texture_sample()`. `CustomPaint.scaling`
  controls its scaling.
- `bezier_cubic` easing, a cubic Bézier curve as CSS `cubic-bezier()`, its
  control points given as the 4 easing arguments
- Live editing of keyframes time and value (float, vector, color, quaternion)
- Live editing of keyframes (they can now be added, inserted and removed live)

### Removed
- CoreVideo capture support (`NGL_CAPTURE_BUFFER_TYPE_COREVIDEO` and
  `NGPU_CAPTURE_BUFFER_TYPE_COREVIDEO`). Users must now import a
  `CVPixelBuffer` as an `ngpu_texture` and blit the frames returned by
  `ngl_draw()` to it
- Support for rendering into an application's OpenGL context:
  `ngl_config_gl.external`, `ngl_config_gl.external_framebuffer` and
  `ngl_gl_wrap_framebuffer()`. Embedding applications must now render offscreen
  and retrieve frames through `ngl_draw()`. Use `ngl_config.shared_gpu_ctx` to
  share GPU resources with another `ngpu_ctx`, or `ngl_config_gl.shared_context`
  to share OpenGL objects with an application context
- Support for rendering into an application's OpenGL context in libngpu:
  `ngpu_ctx_params_gl.external`, `ngpu_ctx_params_gl.external_framebuffer`,
  `ngpu_ctx_gl_wrap_framebuffer()`  and `ngpu_ctx_gl_reset_state()`. Use
  `ngpu_ctx_params_gl.shared_context` to share OpenGL objects with an
  application context
- Reframing transform nodes placed on top of texture nodes
- `uv` and `tex_coord` inputs to the `CustomPaint` and `Effect2DShader` shaders
- `CustomPaint.wrap`, which had no effect
- `CustomPaint` and `Effect2DShader` `glsl_header` and `glsl_color` parameters;
  use `glsl` with a complete `main(const ngl_FragmentInput)` function

### Changed
- The HUD now rely on metrics exported by the NGPU layer instead of inspecting
  the graph, only the count of active nodes remains
- `ngl_configure()` now fails with `NGL_ERROR_BUSY` if a frame obtained from
  `ngl_draw` is still held by the user
- The Android binding is simplified; nodes accepting a value or a node now take
  the plain value (`<name> = NGLFloat(...)`) or the node through a separate
  `<name>Node = NGLUniformFloat(...)`; `NGLNodeOrValue` is removed
- `OffscreenCanvas2D.width` and `OffscreenCanvas2D.height` are now live-changeable
- Timeranges (`TimeRangeFilter`, `TimeRangeFilter2D`, `Effect2DShader`) and
  animation keyframes are now kept as-is and sanitized during evaluation
- `CustomPaint` no longer expands `$` prefixes in GLSL; resources are
  referenced by their key
- The input of an `Effect2DShader` is now named `ngl_texture` instead of `tex`
- Custom paint and effect shader entries receive an `ngl_FragmentInput`
  structure instead of separate coordinate parameters
- 2D canvases use pixel-edge coordinates: pixel centers lie at half-integer
  positions, so a 1:1 texture can be sampled without a half-texel offset
- The Windows build now relies on `clang-cl` instead of `cl` (which is now
  unsupported)


### Fixed
- Non-shareable nodes incorrectly allowed to be shared within a graph after the
  introduction of 2D nodes
- Garbled HUD text when the scene is letter boxed, caused by the overlay being
  sampled off the pixel grid
- HUD overlay clipped by the viewport when `hud_scale` is too large
- Moving animation key frames one at a time could leave them clamped to an
  intermediate state, depending on the order they were moved in
- Media loops not taking `AnimatedTime.time_offset` into account
- Media duration handling when animation keyframe times collapse to a single
  value
- Potential hangs when a media is prefetched multiple times because of live
  edits
- CustomPaint texture-coordinate selection changing after scene serialization
- Public 2D rect coordinates inheriting private anti-aliasing offsets
- Fill texture coordinates stretching when an outside stroke expands the quad
- Partially covered fill pixels discarded at the edge of a DrawRect2D
- `DrawRect2D.content_translate` and `content_orientation` moving the content
  the wrong way for textures stored upside down in memory, such as render
  targets with OpenGL
- `Effect2D` resampling the entire input instead of cropping it when children
  extend beyond the canvas

## [2026.3 / libnopegl 0.15.0][2026.3] - 2026-08-26
### Added
- `Group2D.clip_rect` and `Group2D.clip_corner_radius` to clip a group and all
  its children to an optionally rounded rectangle that follows the group's
  transform
- `DrawRect2D.clip_corner_radius` to support rounded clipping
- `Media.loop` to enable looping during playback, useful for animated images
  (GIF, WebP)
- `add`, `multiply`, `screen`, `darken`, `lighten` and `subtract` artistic
  blending modes on all the nodes exposing a `blending` parameter
- `Scissor` node to restrict the rendering of a scene to a rectangular area of
  the framebuffer
- `depth_mode`, `stencil_mode`, `cull_mode` and `color_write_mask` parameters
  on the draw nodes (when supported) to control the depth, stencil, face
  culling and color write states
- `Stroke2D` node for configuring 2D shape strokes
- `libxxHash` internal dependency for fast hash-map string lookups
- `Effect2DShader` node to define a custom fragment shader for `Effect2D`
- `Effect2D.enabled` parameter to enable/disable the effect
- `Effect2D.shaders` parameter for selecting a list of `Effect2DShader` over
  live-changeable time ranges, including atomic start/end updates
- `Effect2D.bounds` to select the effect bounds (`children`, `canvas`, `rect`)
- `ngl_effect2dshader_set_range()` to set the active time range of an
  `Effect2DShader` atomically

### Fixed
- Incorrect `Effect2D` output positioning when wrapped in another transform

### Changed
- `DrawRect2d`.`corner_radius` changed from `f32` to `vec2` to support
  elliptical corners
- `NGLAndroidCanvas` is now resizable
- Graphics state is now reset by nodes owning a render pass (`RenderToTexture`,
  `Effect2D`, `OffscreenCanvas2D`, `Texture2D`)
- `blending` renamed to `blend_mode`
- `default` blend mode renamed to `disabled`
- `DrawRect2D.rect`, `DrawRect2D.corner_radius` now also accept nodes
- `DrawRect2D.stroke` now accepts a `Stroke2D` node, whose `paint` accepts the
  same paint nodes as `DrawRect2D.fill`
- `ColorFill`, `TextureFill`, `GradientFill`, `Gradient4Fill`, `NoiseFill`, and
  `CustomFill` renamed to `ColorPaint`, `TexturePaint`, `GradientPaint`,
  `Gradient4Paint`, `NoisePaint`, and `CustomPaint` respectively
- `TexturePaint.scaling` is defined relative to the target shape bounds, rather
  than specifically rectangle bounds

### Removed
- `Stroke*.dash*` parameters
- `GraphicConfig` node: the graphics state is now exposed directly on the
  draw nodes (when supported) through the `blend_mode`, `depth_mode`,
  `stencil_mode`, `cull_mode` and `color_write_mask` parameters, and the
  scissor through the `Scissor` node.
- `Stroke`, `StrokeGradient`, and `StrokeGradient4` nodes, use
  `Stroke2D(paint=..., width=..., alignment=...)` instead
- `Effect2D.glsl_header`, `Effect2D.glsl_color` and `Effect2D.resources`, use
  `Effect2D(shaders=[Effect2DShader(...)])` instead

## [2026.2 / libnopegl 0.14.0][2026.2] - 2026-05-25
### Fixed
- `Effect2D` rendertarget size potentially exceeding the GPU max 2D texture
  dimension when children extend far off-canvas
- `ngl-viewer` scene playback stutter
- `Effect2D` rendering bugs (output is y-flipped, output has small offsets
  compared to source, no output when chaining `Effect2D` nodes, ...)

### Changed
- Derive rendertarget (`Texture2D`, `RenderToTexture`, `Effect2D`,
  `OffscreenCanvas2D`) size from parent's viewport dimension

## [2026.1 / libnopegl 0.13.0][2026.1] - 2026-05-21
### Added
- `ngl_get_scene_root()`, `ngl_node_get_type_name()`, `ngl_node_get_children()`
  and `ngl_node_get_params_info()` to introspect the scene graph and its
  parameters at runtime
- `ngl-viewer`: scene-graph tree view with a properties panel for editing node
  parameters
- `CustomTexture.min_filter` and `CustomTexture.mag_filter` parameters to
  control the minification and magnification filters of the imported texture
- `*Fill.premult` to control whether `DrawRect2D` premultiplies the fill color
  by its alpha

## [2026.0 / libnopegl 0.12.0][2026.0] - 2026-05-18
### Added
- `ngl_scene_get_filepaths()` and `ngl_scene_update_filepath()` to introspect
  and manipulate the filepath based parameters in the scene graph
- Live change support for `Media.filename`
- `ngl_get_viewport()` to get the viewport currently in use by the rendering
  context
- `FontFace.index` parameter to select a different face in the font file
- `DrawTexture.texture` now accepts transformation nodes before the texture node
  to serve as a reframing mechanism (the transforms are applied to the texture
  coordinates in a centered `[-1,1]` space with `(-1,-1)` in the bottom left)
- `HexagonalBlur` node to apply a post processing hexagonal bokeh blur effect to a
  texture
- `TextEffect.anchor` and `TextEffect.anchor_ref` to control the character
  relative anchor for scale and rotate transforms
- `DrawMask` node to facilitate alpha masking with textures
- `ngl_config.debug` parameter to enable graphics context debugging
- `ngl-export` tool to export videos for all the scenes from a given script
- Path and text rendering can now control the position of the outline (inner,
  centered, outer, or anything in between) through the `outline_pos` parameter
- `DrawTexture.wrap` parameter to select texture wrap behaviour
- `Texture.premult` parameter to premultiply ngl_texvideo() output color by its
  alpha
- `ngl_error_to_string()` to convert error codes to string messages
- `ngl_node_param_swap_elem` to swap elements within a list
- `Group.children` can be live re-ordered
- `ngl_update()` to trigger graph updates without producing frames
- `ngl_jni_get_env()` to attach and get a JNI environment from any thread
- `CustomTexture` node which allows implementing custom rendering logic
- Android binding and viewer
- Automatic color conversions from one set of primaries to another
- `Canvas2D` node to establish a 2D pixel coordinate space with an orthographic
  projection, serving as the root for 2D scene hierarchies
- `Group2D` node for grouping 2D children with shared transform (translate,
  rotation, scale) and cascading opacity in pixel space
- `DrawRect2D` node for drawing rounded rectangles in pixel coordinates with
  composable fill, stroke, and mask, plus built-in transform, clipping, and
  content reframing controls
- `OffscreenCanvas2D` node to render offscreen a 2D graph
- `Effect2D` node to apply custom effects to a 2D graph
- `TimeRangeFilter2D`, `UserSelect2D` and `UserSwitch2D` nodes
- Bounding box API for the 2D node hierarchy (`Canvas2D`, `Group2D`, `DrawRect2D`):
  `ngl_node_get_bounding_box()` returns the pixel-space axis-aligned bounding
  box, with containers automatically computing the union of their children
- `ngl_get_nodes_at_point()` for hit-testing in pixel coordinates with
  local-space narrow-phase for accurate rotated rectangle picking
- `ngl_node_get_global_transform_matrix()`, `ngl_node_get_global_position()`,
  `ngl_node_get_global_rotation()`, and `ngl_node_get_global_scale()` to query
  the accumulated 2D transform of any node in the hierarchy
- `ngl_node_param_get_*()` functions to read back node parameter values,
  mirroring the existing `ngl_node_param_set_*()` API
- `ngl_node_duplicate()` and `ngl_scene_duplicate()` to duplicate a node graph
  or scene

### Fixed
- Crash when using resizable RTTs with time ranges
- Path and text blur rendering breaking anti-aliasing with small values
- Duplicate `glEGLImageTargetTexture2DOES` call in Android HardwareBuffer
  texture import causing "immutable texture" errors
- `NGLAndroidCanvas` failing on subsequent frames due to EGLImage rebinding on
  an immutable texture; the texture is now recreated before each update

### Changed
- `Text.font_files` text-based parameter is replaced with `Text.font_faces` node
  list which accepts `FontFace` nodes instead
- The `ngl_config` structure and the `ngl_resize()` function do not have a
  `viewport` anymore; it is now automatically calculated internally according to
  the selected resolution and the scene aspect ratio
- `Text.box_{corner,width,height}` are replaced with a 4 component long
  `Text.box` parameter; if 3D positioning is required, traditional transform
  nodes can be used
- `Render*` nodes are renamed to `Draw*`
- `TextEffect.transform` now default to an anchor in the center of the
  characters instead of a distant bottom-left position
- `TextEffect.transform` are now combined on overlapping text effects instead of
  replacing the previous one
- Public anonymous enums (`ngl_log_level`, `ngl_backend_type`,
  `ngl_platform_type`, `ngl_capture_buffer_type`) are now named
- `GraphicConfig.depth_write_mask` is renamed to `GraphicConfig.depth_write`
- `Circle.count`, `Buffer*.count`, `StreamedBuffer*.count` are now unsigned
- `Program.nb_frag_output` is now unsigned
- The `libnopegl` headers are now located in the nopegl sub directory. Users
  must now use `#include <nopegl/nopegl.h>` instead of `#include <nopegl.h>`
- All blur nodes now have a common `blurriness` parameter
- The glow effect of the text and path is reworked; it notably lighten up the
  whole shape and emits less light
- Path and Text effects such as glow, blur or outline have their scale reworked,
  they may appear larger or smaller but they are now more stable when changing
  the point size or DPI
- Path rendering doesn't fill the shape with color anymore when the path is
  opened
- Text outline is now by default on the outer edge, and thus doesn't affect the
  shape of the characters anymore
- `Texture2D.{width,height}`, `Texture2DArray.{width,height,depth}`,
  `Texture3d.{width,height,depth}`, `TextureCube.size`, `TextureView.layer` are
  now unsigned
- `ngl_config.{width,height,samples}` and `ngl_resize()` arguments are now unsigned
- Platform-specific APIs have been moved to dedicated headers:
  `nopegl/nopegl_android.h`, `nopegl/nopegl_opengl.h`
- Android-specific APIs are now only available on Android
- `scene_params.aspect_ratio` -> `scene_params.{width,height}`
- Only resource nodes can be shared within the graph

### Removed
- `Text.aspect_ratio` and `DrawPath.aspect_ratio`, they now match the scene
  aspect ratio
- `GraphicConfig.scissor_test` parameter
- Support for Android < 9.0
- The `small` build option (enabled by default now)
- PySide6-based utilities: `ngl-control`, `ngl-diff`, `ngl-viewer`
- `ngl-ipc`, `ngl-desktop`

## [2024.0 / libnopegl 0.11.0][2024.0] - 2024-02-02
### Added
- `ngl.SceneCfg` now includes the backend capabilities
- `%s_coord_matrix` uniform is now exposed for 2D array and 3D textures
- `ngl_get_backend()` function to retrieve the backend information associated
  with a configured `nope.gl` context
- `ngl-diff` can now set and change the input files from the GUI. While still
  supported, passing them through the command line is not mandatory anymore
- `ngl_scene_ref` and `ngl_scene_unrefp` functions to respectively increment and
  decrement the reference counter of a scene
- `GaussianBlur` node to apply a post processing Gaussian blur effect to a
  scene with a resolution dependent blurriness parameter. The blurriness
  parameter can provide a Gaussian blur effect with a radius up to 126 pixels
- `FastGaussianBlur` node to apply a post processing Gaussian blur effect to a
  scene that is suitable for real time rendering on mobile devices as well as
  providing a resolution independent blurriness parameter
- `forward_transforms` parameter to the `Texture` and `RenderToTexture` nodes
  to enable forwarding of the camera/model transformations
- `Selector` filter to select colors according to their lightness, chroma or hue
- `AnimKeyFrame*` nodes can now be reused at a different time using the
  `Animated*.time_offset` parameter
- `TextEffect.end_time` now automatically uses the scene duration when
  unspecified

### Fixed
- Moving the split position in `ngl-diff`
- Crash in the hwconv module when direct rendering is not possible/enabled
- Export to output files containing spaces in their path on Windows
- Crash when decoding videos on Android with the OpenGLES backend

### Changed
- `ngl.get_backends()` and `ngl.probe_backends()` were mistakenly inverted in
  v2023.2, this is changed back in this release
- `SceneCfg` and `SceneInfo` now use the `Backend` enum instead of a string
- `ngl_configure()` does not update the `backend` field from the user
  configuration anymore and the `config` argument is now const. Users must now
  use `ngl_get_backend()` to get the underlying backend information
- `ngl_scene_init_from_node()` has been replaced with
  `ngl_scene_init()` with the associated `ngl_scene_params` structure
- The `ngl_scene` structure is now private; its parameters can now be obtained
  using `ngl_scene_get_params()`
- The `Texture` and `RenderToTexture` nodes no longer forward the camera/model
  transformations by default

### Removed
- `%s_dimensions` uniform for 2D array and 3D images/textures, users must use
  `textureSize()`/`imageSize()` instead (`%s_dimensions` is still available for
  2D textures)
- `SceneInfo.files` and `SceneCfg.files`

### Removed
- `ngl_scene_freep` function; use `ngl_scene_unrefp` instead

## [2023.4 / libnopegl 0.10.0][2023.4] - 2023-09-28
### Added
- `Eval*` nodes now accept multi-dimensional input resources
- `luma(r,g,b)` and `srgbmix(a,b,x)` functions in eval
- `GridLayout` node to make a grid out of a number of scenes
- `FilterColorMap` node to remap colors using a gradient of color points
- Animated GIF export in the viewer
- `RenderNoise` node to generate fractal noise on the GPU
- `Texture2D` node now accepts a scene as `data_src` and acts as an implicit
  render target (which simplifies the graph when all the features of the
  `RenderToTexture` node are not needed)
- `RenderToTexture` and `Texture2D` nodes can now be automatically resized to
  match screen size if their initial dimensions are left to (0, 0)
- Ability to drag'n drop Python scripts in the Viewer

### Fixed
- Viewer path management on Windows
- Name filters in the export dialog of the viewer
- Viewer export on Windows

### Changed
- The installed `nodes.specs` specifications have been extended to include more
  information (types, choices, etc.)
- The documentation has been reworked, notably to include code examples with
  associated rendering and graph
- `Transform` node now accepts a node as input parameter and can be animated
  this way
- `scene`, `SceneInfo` and `SceneCfg` are now part of `pynopegl` instead of
  `pynopegl-utils`, where they are deprecated

### Removed
- `RenderToTexture.features` as the RTT node is now able to detect
  automatically if the underlying graph requires a depth/stencil buffer

## [2023.3 / libnopegl 0.9.0][2023.3] - 2023-09-01
### Fixed
- Linux and macOS release jobs

## [2023.2 / libnopegl 0.9.0][2023.2] - 2023-09-01
### Added
- Much more detailed typing annotations in `pynopegl`
- `RenderDisplace` node for texture displacement
- Visual scopes support through the `ColorStats`, `RenderHistogram` and
  `RenderWaveform` nodes (see `scopes` example in the demos)
- Multiple modulo functions for the `Eval*` nodes: `mod_e` (euclidean), `mod_f`
  (floored) and `mod_t` (truncated)
- Support for rendering to 3D textures
- Support for 3D textures image load/store
- Support for cube maps image load/store
- Support for array of 2D textures
- External font rendering in the `Text` node
- Fixed scaling in the `Text` node
- Text effects (color, opacity, transform, glow, outline, blur), applicable per
  character/word/lines
- `PathKeyClose` node to close the current sub-path
- `RenderPath` node to render paths visually
- Optional `compat_specs` in the `@scene` decorator to add a version requirement
  constraint
- `ngl-viewer` tool to select, customize and export scenes with a simple and
  intuitive interface

### Changed
- CSV export in the HUD now always prints floats in C locale instead of quoted
- `pynopegl.Context.configure()` now takes a `Config` as argument
- `pynopegl` log levels are now controlled using the `pynopegl.Log` enum
- `max_texture_dimensions_*` capabilities are renamed to `max_texture_dimension_*`
- Backend probing in `pynopegl` now returns a more Pythonic output
- `GraphicConfig.scissor` is now an `ivec4` parameter instead of `vec4`
- `TimeRangeMode*` nodes are removed and `TimeRangeFilter` is simplified to
  handle their role; if multiple ranges are needed simultaneously, a `Group` can
  be used. `TimeRangeFilter.max_idle_time` is removed since its use was limited
  to inter range times (now only a single time segment is handled).
- The API now mandates that node scenes have to be wrapped into a dedicated
  scene object that holds extra metadata (duration, aspect ratio and framerate)
- All counters and size-based arguments in the public API are now using `size_t`
  instead of `int`
- The `Text.valign` and `Text.halign` parameters now also align the text per line
- `Text` rendering has been completely reworked to support more advanced effects
  and smooth rendering at high resolution
- The `@scene` decorator now relies on an explicitly `controls` dictionary
  instead of `**kwargs`
- The `Texture*` nodes now use `linear` filtering by default instead of
  `nearest`

### Removed
- `ResourceProps.variadic` bool flag as it was never a functional interface
- `NGL_CAP_NPOT_TEXTURE` as we mandate full support for textures with
   non-power-of-two dimensions
- Support for OpenGL < 3.3 and OpenGL ES < 3.0 and the associated capabilities:
  `NGL_CAP_BLOCK`, `NGL_CAP_INSTANCED_DRAW`, `NGL_CAP_SHADER_TEXTURE_LOD`,
  `NGL_CAP_TEXTURE_2D_ARRAY`, `NGL_CAP_TEXTURE_3D`, `NGL_CAP_TEXTURE_CUBE`,
  `NGL_CAP_UINT_UNIFORMS`
- GLSL `ngl_tex{2d,3d,cube,2dlod,3dlod,cubelod}()` declarations (users must now
  use `texture()` and `textureLod()` directly). `ngl_texvideo()` is still there
  and is still the preferred picking method

## [2023.1 / libnopegl 0.8.0][2023.1] - 2023-04-07
### Changed
- Project renamed to `nope.gl`

----

## [2023.0 / libnodegl 0.7.0][2023.0] - 2023-03-09
### Fixed
- Color channel difference in `ngl-diff` is now done in linear space

### Added
- Windows DLL information (Copyrights, Version, Name)

### Changed
- The installed `nodes.specs` is now in `JSON` instead of `YAML`
- The default branch is now named `main`

## [2022.8 / libnodegl 0.6.1][2022.8] - 2022-09-22
### Fixed
- Crash with specific draw time sequences in some time filtered diamond-tree
  graphs involving `TimeRangeFilter` nodes keeping some parts of the graph active
- Build `setuptools>=60` on MinGW
- Hooks file synchronization for file names with special chars
- A race condition in `ngl-control` reload mechanism

### Added
- `ngl-diff` can now open images

### Changed
- Improved `ngl-diff` color map

## [2022.7 / libnodegl 0.6.0][2022.7] - 2022-06-07
### Added
- HDR tone mapping support for PQ content

### Fixed
- Visual glitches when seeking with the VAAPI/Vulkan acceleration
- Crash with specific draw time sequences in some time filtered diamond-tree
  graphs
- Memory leak with `Buffer*(count=N)` (only when no data is specified)

### Changed
- Handle OpenGLES as a separate backend build-wise

## [2022.6 / libnodegl 0.5.0][2022.6] - 2022-05-19
### Added
- Mediacodec/Vulkan video acceleration support
- EGL device platform support (allows to support NVIDIA GPUs in headless
  environments)
- Compatibility with static analyzers for symbols discovery in `pynodegl`,
  including typing annotations
- Compatibility with Vulkan devices not supporting host cached memory

### Fixed
- Missing exposed constants in `pynodegl` (some backend capabilities and
  the Wayland platform ID)
- Undefined behavior when using geometries with `Render*` nodes (`Render` node
  is not affected)
- Undefined behavior in sRGB/linear conversions with negative colors

### Changed
- `Buffer.block_field` is now a string corresponding to the field name instead
  of an integer index

## [2022.5 / libnodegl 0.4.0][2022.5] - 2022-05-06
### Fixed
- Missing package data files for `ngl-diff`

## [2022.4 / libnodegl 0.4.0][2022.4] - 2022-05-06
### Added
- Optional `backend_config` field to the `ngl_config` structure (ABI break)
- External OpenGL context support
- `ngl-diff` tool to visually compare videos
- `UniformColor.space` colorspace configuration (sRGB, HSL, HSV)
- `AnimatedColor` and `AnimKeyFrameColor` nodes
- `set_surface_pts` support to the Vulkan backend (Android)

### Fixed
- Various memory leaks
- Hooks session information sometimes not being updated in `ngl-control`

### Removed
- `handle` field from the `ngl_config` structure
- `UniformColorA` (use `UniformColor` instead, with a separate `UniformFloat`
  for the opacity)

## [2022.3 / libnodegl 0.3.0][2022.3] - 2022-04-11
### Added
- `eye`, `center` and `up` Camera parameters can now be node
- Honor [NO_COLOR](https://no-color.org/) environment variable

### Fixed
- A crash happening in the VAAPI context module when both the OpenGL and Vulkan
  backends were enabled.
- A deadlock in `ngl-control` when specifying invalid encoding arguments

## [2022.2 / libnodegl 0.2.0][2022.2] - 2022-03-28
### Added
- `TextureView` node, useful for targeting a specific layer of a texture in RTT
  scenarios
- Initial Vulkan support
- VAAPI/Vulkan video acceleration support
- Metal support through MoltenVK, including VideoToolbox video acceleration
- HDR tone mapping support for HLG content

### Fixed
- Fix OpenGL buffers and textures bindings
- A memory crash happening when resetting the context scene to NULL with the
  HUD active

## [2022.1 / libnodegl 0.1.0][2022.1] - 2022-01-20
### Added
- This Changelog

[2022.1]: https://github.com/NopeForge/nope.gl/releases/tag/v2022.1
[2022.2]: https://github.com/NopeForge/nope.gl/releases/tag/v2022.2
[2022.3]: https://github.com/NopeForge/nope.gl/releases/tag/v2022.3
[2022.4]: https://github.com/NopeForge/nope.gl/releases/tag/v2022.4
[2022.5]: https://github.com/NopeForge/nope.gl/releases/tag/v2022.5
[2022.6]: https://github.com/NopeForge/nope.gl/releases/tag/v2022.6
[2022.7]: https://github.com/NopeForge/nope.gl/releases/tag/v2022.7
[2022.8]: https://github.com/NopeForge/nope.gl/releases/tag/v2022.8
[2023.0]: https://github.com/NopeForge/nope.gl/releases/tag/v2023.0
[2023.1]: https://github.com/NopeForge/nope.gl/releases/tag/v2023.1
[2023.2]: https://github.com/NopeForge/nope.gl/releases/tag/v2023.2
[2023.3]: https://github.com/NopeForge/nope.gl/releases/tag/v2023.3
[2023.4]: https://github.com/NopeForge/nope.gl/releases/tag/v2023.4
[2024.0]: https://github.com/NopeForge/nope.gl/releases/tag/v2024.0
[2026.0]: https://github.com/NopeForge/nope.gl/releases/tag/v2026.0
[2026.1]: https://github.com/NopeForge/nope.gl/releases/tag/v2026.1
[2026.2]: https://github.com/NopeForge/nope.gl/releases/tag/v2026.2
[2026.3]: https://github.com/NopeForge/nope.gl/releases/tag/v2026.3
[2026.4]: https://github.com/NopeForge/nope.gl/releases/tag/v2026.4
[2026.5]: https://github.com/NopeForge/nope.gl/releases/tag/v2026.5
[2026.6]: https://github.com/NopeForge/nope.gl/releases/tag/v2026.6
[2026.7]: https://github.com/NopeForge/nope.gl/releases/tag/v2026.7
[2026.8]: https://github.com/NopeForge/nope.gl/releases/tag/v2026.8
[2026.9]: https://github.com/NopeForge/nope.gl/releases/tag/v2026.9
[2026.10]: https://github.com/NopeForge/nope.gl/releases/tag/v2026.10
[2026.11]: https://github.com/NopeForge/nope.gl/releases/tag/v2026.11
[2026.12]: https://github.com/NopeForge/nope.gl/releases/tag/v2026.12
