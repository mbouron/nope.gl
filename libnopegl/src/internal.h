/*
 * Copyright 2023-2026 Matthieu Bouron <matthieu.bouron@gmail.com>
 * Copyright 2016-2022 GoPro Inc.
 *
 * Licensed to the Apache Software Foundation (ASF) under one
 * or more contributor license agreements.  See the NOTICE file
 * distributed with this work for additional information
 * regarding copyright ownership.  The ASF licenses this file
 * to you under the Apache License, Version 2.0 (the
 * "License"); you may not use this file except in compliance
 * with the License.  You may obtain a copy of the License at
 *
 *   http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing,
 * software distributed under the License is distributed on an
 * "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
 * KIND, either express or implied.  See the License for the
 * specific language governing permissions and limitations
 * under the License.
 */

#ifndef INTERNAL_H
#define INTERNAL_H

#include <stdbool.h>
#include <stdlib.h>

#include "config.h"

#if defined(HAVE_VAAPI)
#include "vaapi_ctx.h"
#endif

#if defined(TARGET_ANDROID)
#include "android_ctx.h"

struct nmd_frame;

enum ngli_ahardware_buffer_type {
    NGLI_AHARDWARE_BUFFER_TYPE_MEDIACODEC_FRAME,
    NGLI_AHARDWARE_BUFFER_TYPE_CUSTOM_TEXTURE,
};

struct ngli_ahardware_buffer {
    enum ngli_ahardware_buffer_type type;
    union {
        struct nmd_frame *mediacodec_frame;
        struct {
            AHardwareBuffer *hardware_buffer;
            struct ngpu_texture *texture;
            void (*release)(void *arg, int fence_fd);
            void *arg;
        } custom_texture;
    };
};
#endif

#include <nopegpu/nopegpu.h>

#include "aabb.h"
#include "hud.h"
#include "math_utils.h"
#include "node2d.h"
#include "node_graph.h"
#include "slug.h"
#include "nopegl/nopegl.h"
#include "params.h"
#include "timerange.h"
#include "libnopeutil/darray.h"
#include "libnopeutil/hmap.h"
#include "utils/job_queue.h"
#include "libnopeutil/pthread_compat.h"
#include "libnopeutil/refcount.h"
#include "libnopeutil/utils.h"

struct node_class;

NGLI_DECLARE_DARRAY_WITH_NAME(ngli_mat4_darray, struct ngli_mat4);
NGLI_DECLARE_DARRAY_WITH_NAME(ngli_f64_darray, double);
NGLI_DECLARE_DARRAY_WITH_NAME(ngli_u32_darray, uint32_t);
NGLI_DECLARE_DARRAY_WITH_NAME(ngli_node_darray, struct ngl_node *);
NGLI_DEFINE_DARRAY_FIND(ngli_node_darray)

struct api_impl {
    int (*configure)(struct ngl_ctx *s, const struct ngl_config *config);
    int (*resize)(struct ngl_ctx *s, uint32_t width, uint32_t height);
    int (*get_viewport)(struct ngl_ctx *s, int32_t *viewport);
    int (*set_capture_buffer)(struct ngl_ctx *s, void *capture_buffer);
    int (*set_scene)(struct ngl_ctx *s, struct ngl_scene *scene);
    int (*prepare_draw)(struct ngl_ctx *s, double t);
    int (*draw)(struct ngl_ctx *s, double t, struct ngpu_fence *wait_fence, struct ngpu_fence **signal_fence);
    void (*reset)(struct ngl_ctx *s, int action);

    /* Invoke a callback with the backend ready to issue GPU work */
    int (*dispatch)(struct ngl_ctx *s, int (*fn)(struct ngl_ctx *, void *), void *arg);
};

void ngli_free_text_builtin_atlas(void *user_arg, void *data);

struct text_builtin_atlas {
    struct slug *slug;
    struct slug_glyph_data slug_data[256];
};

struct ngli_frame_stats {
    int64_t cpu_update_time;
    int64_t cpu_draw_time;
    int64_t gpu_draw_time;
    uint64_t node_count;
    uint64_t active_node_count;
    struct ngpu_frame_stats gpu;
    struct ngpu_memory_stats memory;
};

struct ngl_ctx {
    int configured;
    const struct api_impl *api_impl;
    struct ngpu_ctx *gpu_ctx;
    struct ngpu_rendertarget_layout default_rendertarget_layout;
    struct ngl_scene *scene;
    struct ngl_config config;
    struct ngl_backend backend;
    struct ngpu_viewport viewport;
    struct ngpu_scissor scissor;
    struct ngpu_rendertarget *current_rendertarget;
    struct ngli_mat4 default_modelview_matrix;
    struct ngli_mat4 default_projection_matrix;
    struct ngli_mat4_darray modelview_matrix_stack;
    struct ngli_mat4_darray projection_matrix_stack;
    struct ngli_mat4 transform_2d_matrix;
    float opacity_2d;
    struct ngli_mat4 projection_2d_matrix;
    float canvas_2d_width;
    float canvas_2d_height;
#define NGLI_MAX_CLIPS_2D 8
    struct ngli_clip2d clips_2d[NGLI_MAX_CLIPS_2D];
    size_t nb_clips_2d;
    struct ngpu_staging_buffer **update_staging_buffers;
    struct ngpu_staging_buffer **draw_staging_buffers;
    struct ngpu_staging_buffer *current_staging_buffer;

    /* Range over which the playback loops, empty if it does not (see ngl_set_loop_range()) */
    struct ngli_timerange loop_range;

    /*
     * Array of nodes that are candidate to either prefetch (active) or release
     * (non-active). Nodes are inserted from bottom (leaves) up to the top
     * (root).
     */
    struct ngli_node_darray activitycheck_nodes;

    /*
     * Array of nodes that have a bounding box and that are candidate to
     * spatial queries.
     */
    struct ngli_node_darray bounding_box_nodes;
    struct ngli_node_darray intersecting_nodes;

    /*
     * Nodes this context has initialized and holds resources for.
     *
     * Tracked independently of the scene graph: a node's resources belong to
     * the context so reclaiming them can not rely on the node still being
     * reachable from the scene root.
     */
    struct ngli_node_darray resource_nodes;

    /* Nodes not up to date after the last update, updated again by the next one */
    struct ngli_node_darray pending_nodes;

    struct hmap *text_builtin_atlasses; // struct text_builtin_atlas

#if defined(HAVE_VAAPI)
    struct vaapi_ctx vaapi_ctx;
#endif
#if defined(TARGET_ANDROID)
    struct android_ctx android_ctx;
    NGLI_DARRAY(struct ngli_ahardware_buffer) ahardware_buffers;
    struct customtexture_priv *custom_textures;
#endif
    struct hud *hud;
    struct ngli_frame_stats frame_stats;

    struct ngli_queue background_queue;

    /*
     * Set while the context is running node callbacks: an update, a draw, a
     * scene association, a teardown, or a live edit. Public context operations
     * and nested backend dispatches are refused for the duration.
     */
    bool in_node_callbacks;

    bool in_frame;
    uint64_t draw_count;

    /*
     * Array of frame slots tracking the borrow/release state of the ngl_frames.
     * Protected by frame_slots_lock since ngl_draw() and ngl_frame_release()
     * may run concurrently on different threads (producer/consumer split).
     */
    pthread_mutex_t frame_slots_lock;
    struct ngli_frame_slot {
        /*
         * Non-NULL while the frame is held by the ngl_draw() caller.
         */
        struct ngl_frame *frame;
        /*
         * Fence supplied by the consumer via ngl_frame_release(). The next
         * ngl_draw() picking this slot inserts it as a GPU wait fence before
         * rendering.
         */
        struct ngpu_fence *release_fence;
    } *frame_slots;
    uint32_t nb_frame_slots;
};

#define NGLI_ACTION_KEEP_SCENE  0
#define NGLI_ACTION_UNREF_SCENE 1

int ngli_ctx_configure(struct ngl_ctx *s, const struct ngl_config *config);
int ngli_ctx_resize(struct ngl_ctx *s, uint32_t width, uint32_t height);
int ngli_ctx_get_viewport(struct ngl_ctx *s, int32_t *viewport);
int ngli_ctx_set_capture_buffer(struct ngl_ctx *s, void *capture_buffer);
int ngli_ctx_set_scene(struct ngl_ctx *s, struct ngl_scene *scene);
int ngli_ctx_prepare_draw(struct ngl_ctx *s, double t);
int ngli_ctx_draw(struct ngl_ctx *s, double t, struct ngpu_fence *wait_fence, struct ngpu_fence **signal_fence);
void ngli_ctx_reset(struct ngl_ctx *s, int action);
#if defined(TARGET_ANDROID)
/*
 * Prevent the buffer producer (decoder, HWUI, ...) from reusing a buffer while
 * the GPU is reading it. During an update or draw, queue the buffer until
 * submission and release it with a fence. Otherwise wait for GPU idle.
 *
 * Takes ownership of the buffer.
 */
void ngli_ctx_release_ahardware_buffer(struct ngl_ctx *s, struct ngli_ahardware_buffer buffer);
#endif

int ngli_ctx_dispatch(struct ngl_ctx *s, int (*fn)(struct ngl_ctx *, void *), void *arg);
void ngli_ctx_release_resources(struct ngl_ctx *s);
void ngli_ctx_release_detached_resources(struct ngl_ctx *s);

void ngli_ctx_drop_scene(struct ngl_ctx *s);

struct livectl {
    union ngl_livectl_data val;
    char *id;
    union ngl_livectl_data min;
    union ngl_livectl_data max;
};

#define NGLI_NODE_NONE 0xffffffff

enum node_state {
    NGLI_NODE_STATE_INIT_FAILED   = -1,
    NGLI_NODE_STATE_UNINITIALIZED = 0, /* post uninit(), default */
    NGLI_NODE_STATE_INITIALIZED   = 1, /* post init() or release() */
    NGLI_NODE_STATE_READY         = 2, /* post prefetch() */
};

struct ngl_node {
    const struct node_class *cls;
    struct ngl_ctx *ctx;
    struct ngl_scene *scene;

    void *opts;

    enum node_state state;
    bool prepared;
    bool is_active;

    bool force_release_prefetch;
    bool pending; // in ngl_ctx.pending_nodes

    double visit_time;
    double prefetch_time;
    double prefetch_delay;
    struct ngli_timerange update_range;
    double last_update_time;
    uint64_t traversal_id;

    int refcount;

    struct ngpu_rendertarget_layout prepared_rendertarget_layout;

    struct ngli_node_darray children;
    struct ngli_node_darray parents;
    size_t scene_index; // position in ngl_scene.nodes, while associated with a scene
    size_t resource_index; // position in ngl_ctx.resource_nodes, while holding resources

    char *label;

    void *priv_data;
};

NGLI_DECLARE_DARRAY_WITH_NAME(ngli_str_darray, char *);
NGLI_DECLARE_DARRAY_WITH_NAME(ngli_ptr_darray, uint8_t *);

struct ngl_scene {
    struct ngli_rc rc;
    struct ngl_ctx *ctx;
    struct ngl_scene_params params;
    struct ngli_node_darray nodes; // set of all the nodes in the graph
    struct ngli_str_darray files; // files path strings (array of char *)
    struct ngli_ptr_darray files_par; // file based parameters pointers (array of uint8_t *)
};

enum node_category {
    NGLI_NODE_CATEGORY_NONE,
    NGLI_NODE_CATEGORY_VARIABLE,
    NGLI_NODE_CATEGORY_TEXTURE,
    NGLI_NODE_CATEGORY_BUFFER,
    NGLI_NODE_CATEGORY_BLOCK,
    NGLI_NODE_CATEGORY_IO,
    NGLI_NODE_CATEGORY_DRAW, /* node executes a graphics ngpu_pipeline */
    NGLI_NODE_CATEGORY_TRANSFORM,
};

#define NGLI_NODE2D_TYPES_LIST (const uint32_t[]){ \
    NGL_NODE_CANVAS2D,                             \
    NGL_NODE_CLIP2D,                               \
    NGL_NODE_DRAWPATH2D,                           \
    NGL_NODE_DRAWRECT2D,                           \
    NGL_NODE_EFFECT2D,                             \
    NGL_NODE_GROUP2D,                              \
    NGL_NODE_LAYER2D,                              \
    NGL_NODE_MASK2D,                               \
    NGL_NODE_OFFSCREENCANVAS2D,                    \
    NGL_NODE_PATHFOLLOW2D,                         \
    NGL_NODE_TEXT2D,                               \
    NGL_NODE_TIMERANGEFILTER2D,                    \
    NGL_NODE_USERSELECT2D,                         \
    NGL_NODE_USERSWITCH2D,                         \
    NGLI_NODE_NONE}                                \

/*
 * Node is an exposed live control.
 *
 * A few important notes when setting this flag:
 *
 * - the private node context must contain a livectl struct, and
 *   node_class.livectl_offset must point to it (we can not have any static
 *   check for this because 0 is a valid offset)
 * - an option named "live_id" must be exposed in the parameters (and
 *   associated with `livectl.id`)
 * - the value parameter can have any arbitrary name but must be present before
 *   "live_id", point to `livectl.val`, and has to be the first parameter
 *   flagged with NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE
 */
#define NGLI_NODE_FLAG_LIVECTL (1 << 0)

/*
 * Node is shareable
 */
#define NGLI_NODE_FLAG_SHAREABLE (1 << 1)

/*
 * Node is a 2D node participating in the 2D scene graph.
 *
 * Important notes when setting this flag:
 *
 * - the first member of the private node context must be a ngli_node2d_info struct
 * - the node must not be shared across multiple parents (the 2D hierarchy
 *   must form a tree, not a DAG); this is enforced at attachment time
 */
#define NGLI_NODE_FLAG_2D  (1 << 2)

/*
 * Specifications of a node.
 *
 * Description of the callbacks attributes:
 *
 * - reentrant:
 *    + yes: callback will be called multiple time in diamond shaped tree
 *    + no: callback will be called only once in a diamond shaped tree
 * - execution order:
 *    + leaf/children first: callbacks are called in ascent order
 *    + root/parents first: callbacks are called in descent order
 *    + loose: each node decides (implies a manual dispatch)
 * - dispatch:
 *    + manual: the callback takes over / decides the dispatch to the children
 *    + managed: internals (nodes.c) are responsible for running the descent
 *               into children (meaning it controls ascent/descent order)
 *    + delegated: alias for "manual + managed", meaning managed by default
 *                 unless the callback is defined which take over the default
 *                 behavior
 */
struct node_class {
    uint32_t id;
    enum node_category category;
    const char *name;


    /************************
     * Init stage callbacks *
     ************************/

    /*
     * Initialize the node private context.
     *
     * reentrant: no (comparing state against NGLI_NODE_STATE_INITIALIZED)
     * execution-order: leaf first
     * dispatch: managed
     * when: called during set_scene() / internal node_set_ctx()
     */
    int (*init)(struct ngl_node *node);

    /*
     * Prepare the node rendering resources after all nodes have been
     * initialized.
     *
     * Resources created here may depend on the render state inherited from
     * parent nodes, particularly the rendertarget layout used to create
     * pipelines. If a node moves to a position in the graph with a different
     * render state, it must be prepared again. The unprepare callback must
     * therefore release all resources created here.
     *
     * reentrant: no (a second prepare must be preceded by an unprepare)
     * execution-order: leaf first
     * dispatch: managed
     * when: after init, during scene attachment or live graph preparation
     */
    int (*prepare)(struct ngl_node *node,
                   const struct ngpu_rendertarget_layout *rendertarget_layout);

    /*
     * Release all resources created by prepare, leaving the node initialized.
     *
     * Required for any node whose prepare creates resources. This allows a
     * subtree to be prepared again for a different render state without
     * returning to the uninitialized state.
     *
     * Called before uninit for a prepared node, and after a failed prepare to
     * clean up partial state. A node that was initialized but never prepared
     * goes directly to uninit. Release only resources created by prepare;
     * resources created by init must be released by uninit.
     *
     * reentrant: no (guarded by node->prepared, except after a failed prepare)
     * execution-order: root first
     * dispatch: managed
     * when: before a re-prepare, and during uninit
     */
    void (*unprepare)(struct ngl_node *node);

    /*
     * Override the rendertarget layout passed to children during prepare; the
     * layout is initialized to the parent one before the call.
     *
     * Useful for nodes that change the rendertarget layout of their subtree
     * (RenderToTexture, Effect2D, OffscreenCanvas2D, Texture2D).
     */
    void (*get_rendertarget_layout)(const struct ngl_node *node,
                                    struct ngpu_rendertarget_layout *layout);

    /*
     * Report which aspects (depth, stencil) of the render pass the node uses,
     * as a bitmask of NGLI_RENDERPASS_USAGE_* flags. A node issuing multiple
     * draws must report the union of the usages of its pipelines.
     *
     * dispatch: managed (through ngli_node_get_renderpass_reqs())
     */
    uint32_t (*get_renderpass_usage)(const struct ngl_node *node);


    /*******************************
     * Draw/update stage callbacks *
     *******************************/

    /*
     * Visit children and mark whether their resources are needed. A child can
     * be active before it is visible so it can prepare resources in advance.
     * Time filters also adjust `range` to describe when their children can be
     * updated and which timestamp they will receive.
     *
     * The callback MUST forward the call, even if the purpose is to disable
     * the branch.
     *
     * reentrant: yes (potentially with a different is_active flag)
     * execution-order: root first
     * dispatch: delegated
     * when: first step during an api draw call
     */
    int (*visit)(struct ngl_node *node, bool is_active, double t, const struct ngli_prefetch_range *range);

    /*
     * Allocate resources or start background work so the node is ready for
     * its first update. These resources are kept while the node is active
     * and freed by the release callback.
     *
     * `node->prefetch_time` is the timestamp to prepare for: the time expected
     * by the node's first update, or -1 if no upcoming update was found. Media
     * nodes map this timestamp through time_anim before seeking. The separate
     * TimeRangeFilter `prefetch_time` option controls how early preparation
     * can start.
     *
     * `node->prefetch_delay` is the number of scene seconds until that update
     * can happen. A shared node prepares for the branch with the shortest
     * delay, even if that branch requests a later timestamp.
     *
     * Once resources are ready, this callback is skipped until they are released.
     *
     * reentrant: no (comparing state against NGLI_NODE_STATE_READY)
     * execution-order: leaf first
     * dispatch: managed
     * when: follows the visit phase, as part of
     *       ngli_node_honor_release_prefetch() (comes after the release)
     */
    int (*prefetch)(struct ngl_node *node);

    /*
     * Reset node update time (and other potential state used in the update) to
     * force an update during the next api draw call.
     *
     * reentrant: yes
     * execution-order: leaf first
     * dispatch: managed
     * when: any time a parameter is live-changed
     */
    void (*invalidate)(struct ngl_node *node);

    /*
     * Apply a new ctx->loop_range to the prefetched resources without
     * waiting for the next update. update() must still handle a changed
     * loop range by itself; this only makes the change take effect earlier.
     *
     * This allows a node to prepare for the new loop wrap even when update() is
     * not called, e.g. while playback is paused or before its first update.
     *
     * If resources have not been prefetched, leave their configuration to
     * prefetch().
     *
     * reentrant: yes
     * execution-order: loose
     * dispatch: managed
     * when: ngl_set_loop_range(), for every node of the scene
     */
    int (*set_loop_range)(struct ngl_node *node);

    /*
     * Update CPU/GPU resources according to the time.
     *
     * reentrant: no (based on node last_update_time)
     * execution-order: loose
     * dispatch: manual
     * when: straight after ngli_node_honor_release_prefetch()
     */
    int (*update)(struct ngl_node *node, double t);

    /*
     * Execute pre-render work (render-to-texture, compute dispatches, blur
     * passes) before the main render pass begins.
     *
     * reentrant: yes
     * execution-order: loose
     * dispatch: delegated (default: ngli_node_pre_draw_children)
     */
    void (*pre_draw)(struct ngl_node *node);

    /*
     * Apply transforms and execute graphics and compute pipelines.
     *
     * reentrant: yes (because the leaf of a diamond tree must be drawn for
     *            each path)
     * execution-order: loose
     * dispatch: manual
     * when: after scene has been update for a given time (which can be a no-op
     *       since it's non reentrant)
     */
    void (*draw)(struct ngl_node *node);

    /*
     * Must release resources (allocated during the prefetch phase) that will
     * not be used any time soon, or query a stop to potential background
     * processing (typically nope.media).
     *
     * The symmetrical callback for release is the prefetch callback.
     *
     * reentrant: no (comparing state against NGLI_NODE_STATE_READY)
     * execution-order: root first
     * dispatch: managed
     * when: follows the visit phase, as part of ngli_node_honor_release_prefetch()
     */
    void (*release)(struct ngl_node *node);


    /************************
     * Exit stage callbacks *
     ************************/

    /*
     * Must delete everything not released by the release callback. If
     * implemented, the release callback will always be called before uninit.
     *
     * reentrant: no (comparing state against NGLI_NODE_STATE_READY)
     * execution-order: root first
     * dispatch: managed
     * when: called during set_scene() / internal node_set_ctx()
     */
    void (*uninit)(struct ngl_node *node);

    /*
     * Must delete any extra resources still held by the node. This is typically
     * useful to delete user-provided data.
     *
     * reentrant: no
     * execution-order: loose
     * dispatch: managed
     * when: called when the node is about be freed
     */
    void (*free)(struct ngl_node *node);

    char *(*info_str)(const struct ngl_node *node);
    size_t opts_size;
    size_t priv_size;
    const struct node_param *params;
    const char *params_id;
    size_t livectl_offset;
    size_t node2d_offset;
    uint32_t flags;
    const char *file;
};

/* Internal scene API */
int ngli_scene_deserialize(struct ngl_scene *s, const char *str);
char *ngli_scene_serialize(const struct ngl_scene *s);
char *ngli_scene_dot(const struct ngl_scene *s);
void ngli_scene_update_filepath_ref(struct ngl_node *node, const struct node_param *par);

struct ngli_scene_subtree_check_ctx {
    const struct ngl_ctx *ctx;
    uint64_t visiting_id;
    uint64_t visited_id;
};

int ngli_scene_check_subtree(const struct ngl_scene *s,
                             const struct ngli_scene_subtree_check_ctx *check_ctx,
                             struct ngl_node *node);

int ngli_scene_add_edges(struct ngl_node *parent, size_t index,
                         size_t nb_nodes, struct ngl_node **nodes);
void ngli_scene_remove_edges_at(struct ngl_node *parent, size_t index, size_t nb_nodes);
void ngli_scene_remove_edges(struct ngl_node *parent, struct ngli_node_graph_range range,
                             size_t nb_nodes, struct ngl_node * const *nodes);
void ngli_scene_swap_edges(struct ngl_node *parent, size_t from, size_t to);
void ngli_scene_move_edge(struct ngl_node *parent, size_t from, size_t to);

struct aabb ngli_node_compute_children_bounding_box(struct ngl_node *const *children, size_t nb_children);
float ngli_node_compute_children_effect_margin(struct ngl_node *const *children, size_t nb_children);

int ngli_node_check_not_traversing(const struct ngl_node *node);
int ngli_node_prepare(struct ngl_node *node,
                      const struct ngpu_rendertarget_layout *rendertarget_layout);
int ngli_node_prepare_nodes(struct ngl_ctx *ctx, size_t nb_nodes, struct ngl_node *const *nodes,
                            const struct ngpu_rendertarget_layout *rendertarget_layout);
int ngli_node_visit(struct ngl_node *node, bool is_active, double t, const struct ngli_prefetch_range *range);
int ngli_node_honor_release_prefetch(struct ngl_node *scene, double t);
int ngli_node_update(struct ngl_node *node, double t);
int ngli_node_update_children(struct ngl_node *node, double t);
void ngli_node_pre_draw(struct ngl_node *node);
void ngli_node_pre_draw_children(struct ngl_node *node);
int ngli_prepare_draw(struct ngl_ctx *s, double t);
void ngli_node_draw(struct ngl_node *node);
void ngli_node_draw_children(struct ngl_node *node);
void ngli_node_invalidate_branch(struct ngl_node *node);
void ngli_node_set_pending(struct ngl_node *node);

int ngli_node_attach_ctx(struct ngl_node *node, struct ngl_ctx *ctx);
int ngli_node_set_ctx(struct ngl_node *node, struct ngl_ctx *ctx);

void ngli_node_get_rendertarget_layout(const struct ngl_node *node,
                                       struct ngpu_rendertarget_layout *rendertarget_layout);

int ngli_is_default_label(const char *class_name, const char *str);

int ngli_node_check_params_sanity(const struct ngl_node *node);

const struct node_param *ngli_node_param_find(const struct ngl_node *node, const char *key,
                                              uint8_t **base_ptrp);
int ngli_node_param_notify(struct ngl_node *node, const struct node_param *par);

#endif
