/*
 * Copyright 2024-2026 Matthieu Bouron <matthieu.bouron@gmail.com>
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

#include <float.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aabb.h"
#include "internal.h"
#include "node_graph.h"
#include "node_graph_edit.h"
#include "node2d.h"
#include "math_utils.h"
#include "log.h"
#include "node_uniform.h"
#include "nodes_register.h"
#include "nopegl/nopegl.h"
#include "params.h"
#include "timerange.h"
#include "libnopeutil/hmap.h"
#include "libnopeutil/memory.h"
#include "libnopeutil/string.h"
#include "libnopeutil/utils.h"

/* We depend on the monotonically incrementing by 1 property of these fields */
NGLI_STATIC_ASSERT(NGL_NODE_UNIFORMVEC4      - NGL_NODE_UNIFORMFLOAT       == 3, "node uniform vec flt");
NGLI_STATIC_ASSERT(NGL_NODE_ANIMKEYFRAMEVEC4 - NGL_NODE_ANIMKEYFRAMEFLOAT  == 3, "node animkf vec flt");
NGLI_STATIC_ASSERT(NGL_NODE_ANIMATEDVEC4     - NGL_NODE_ANIMATEDFLOAT      == 3, "node anim vec flt");

/* Warning: the common node parameters *must* not include any node-based parameter */
#define OFFSET(x) offsetof(struct ngl_node, x)
const struct node_param ngli_base_node_params[] = {
    {"label",     NGLI_PARAM_TYPE_STR,      OFFSET(label)},
    {NULL}
};

static void *aligned_allocz(size_t size)
{
    void *ptr = ngli_try_malloc_aligned(NGLI_ALIGN_VAL, size);
    if (!ptr)
        return NULL;
    memset(ptr, 0, size);
    return ptr;
}

static struct ngl_node *node_create(const struct node_class *cls)
{
    struct ngl_node *node;
    const size_t node_size = NGLI_ALIGN(sizeof(*node), NGLI_ALIGN_VAL);
    const size_t opts_size = NGLI_ALIGN(cls->opts_size, NGLI_ALIGN_VAL);
    const size_t priv_size = NGLI_ALIGN(cls->priv_size, NGLI_ALIGN_VAL);

    node = aligned_allocz(node_size + opts_size + priv_size);
    if (!node)
        return NULL;
    node->opts = ((uint8_t *)node) + node_size;
    node->priv_data = ((uint8_t *)node->opts) + opts_size;

    /* Make sure the node, opts, and its private data are properly aligned */
    ngli_assert(NGLI_IS_ALIGNED((uintptr_t)node, NGLI_ALIGN_VAL));
    ngli_assert(NGLI_IS_ALIGNED((uintptr_t)node->opts, NGLI_ALIGN_VAL));
    ngli_assert(NGLI_IS_ALIGNED((uintptr_t)node->priv_data, NGLI_ALIGN_VAL));

    node->cls = cls;
    ngli_params_init(node->opts, cls->params);
    node->last_update_time = -1.;
    node->visit_time = -1.;

    node->refcount = 1;

    node->state = NGLI_NODE_STATE_UNINITIALIZED;

    return node;
}

#define DEF_NAME_CHR(c) (((c) >= 'A' && (c) <= 'Z') ? (c) ^ 0x20 : (c))

static char *node_default_label(const char *class_name)
{
    char *label = ngli_strdup(class_name);
    if (!label)
        return NULL;
    for (size_t i = 0; label[i]; i++)
        label[i] = DEF_NAME_CHR(label[i]);
    return label;
}

int ngli_is_default_label(const char *class_name, const char *str)
{
    const size_t len = strlen(class_name);
    if (len != strlen(str))
        return 0;
    for (size_t i = 0; i < len; i++)
        if (DEF_NAME_CHR(class_name[i]) != str[i])
            return 0;
    return 1;
}

#define REGISTER_NODE(type_name, cls)           \
    case type_name: {                           \
        extern const struct node_class cls;     \
        ngli_assert(cls.id == type_name);       \
        return &cls;                            \
    }                                           \

static const struct node_class *get_node_class(uint32_t type)
{
    switch (type) {
        NODE_MAP_TYPE2CLASS(REGISTER_NODE)
        default:
            return NULL;
    }
}

struct ngl_node *ngl_node_create(uint32_t type)
{
    const struct node_class *cls = get_node_class(type);
    if (!cls) {
        LOG(ERROR, "unknown node type 0x%x", type);
        return NULL;
    }

    struct ngl_node *node = node_create(cls);
    if (!node)
        return NULL;

    if (ngli_params_set_defaults((uint8_t *)node, ngli_base_node_params) < 0 ||
        ngli_params_set_defaults(node->opts, node->cls->params) < 0) {
        ngl_node_unrefp(&node);
        return NULL;
    }

    node->label = node_default_label(node->cls->name);
    if (!node->label) {
        ngl_node_unrefp(&node);
        return NULL;
    }

    LOG(VERBOSE, "CREATED %s @ %p", node->label, node);

    return node;
}

static void node_release(struct ngl_node *node)
{
    if (node->state != NGLI_NODE_STATE_READY)
        return;

    ngli_assert(node->ctx);
    if (node->cls->release) {
        TRACE("RELEASE %s @ %p", node->label, node);
        node->cls->release(node);
    }
    if (node->pending) {
        struct ngli_node_darray *pending_nodes = &node->ctx->pending_nodes;
        ngli_darray_remove(pending_nodes, ngli_node_darray_find(pending_nodes, node));
        node->pending = false;
    }
    node->state = NGLI_NODE_STATE_INITIALIZED;
    node->last_update_time = -1.;
}

/*
 * Registry of the nodes a context holds resources for.
 *
 * Entered on init and left on uninit, so registered is exactly "initialized by
 * this context". The reference kept here is what allows those resources to be
 * reclaimed from the context side rather than depending on the node still being
 * part of a scene.
 */
static int ctx_register_node(struct ngl_ctx *ctx, struct ngl_node *node)
{
    if (ngli_darray_try_push(&ctx->resource_nodes, node) < 0)
        return NGL_ERROR_MEMORY;
    node->resource_index = ctx->resource_nodes.count - 1;
    ngl_node_ref(node);
    return 0;
}

static void ctx_unregister_node(struct ngl_ctx *ctx, struct ngl_node *node)
{
    const size_t index = node->resource_index;
    ngli_assert(index < ctx->resource_nodes.count && ctx->resource_nodes.data[index] == node);

    /* Swap with the last node for an unordered O(1) removal; the registry order
     * carries no meaning, see ctx_uninit_nodes(). */
    ctx->resource_nodes.data[index] = *ngli_darray_pop(&ctx->resource_nodes);
    ctx->resource_nodes.data[index]->resource_index = index;

    /*
     * Callers keep using the node after it is uninitialized, so this must
     * not be the reference that frees it. Either the graph holds one, or the
     * caller took one for the duration.
     */
    ngli_assert(node->refcount > 1);
    ngl_node_unrefp(&node);
}

static void node_unprepare_self(struct ngl_node *node)
{
    if (!node->prepared)
        return;
    node->prepared = false;

    if (node->cls->unprepare)
        node->cls->unprepare(node);
}

static void node_uninit_state(struct ngl_node *node)
{
    if (node->state == NGLI_NODE_STATE_UNINITIALIZED)
        return;

    ngli_assert(node->ctx);
    node_release(node);
    node_unprepare_self(node);

    if (node->cls->uninit) {
        LOG(VERBOSE, "UNINIT %s @ %p", node->label, node);
        node->cls->uninit(node);
    }
    memset(node->priv_data, 0, node->cls->priv_size);
    node->state = NGLI_NODE_STATE_UNINITIALIZED;
    node->prepared = false;
    node->visit_time = -1.;
}

static void node_uninit(struct ngl_node *node)
{
    if (node->state == NGLI_NODE_STATE_UNINITIALIZED)
        return;
    node_uninit_state(node);
    ctx_unregister_node(node->ctx, node);
    node->ctx = NULL;
}

static int node_init(struct ngl_node *node)
{
    if (node->state != NGLI_NODE_STATE_UNINITIALIZED)
        return 0;

    ngli_assert(node->ctx);

    int reg_ret = ctx_register_node(node->ctx, node);
    if (reg_ret < 0)
        return reg_ret;

    if (node->cls->init) {
        LOG(VERBOSE, "INIT %s @ %p", node->label, node);
        int ret = node->cls->init(node);
        if (ret < 0) {
            LOG(ERROR, "initializing node %s failed: %s", node->label, NGLI_RET_STR(ret));
            node->state = NGLI_NODE_STATE_INIT_FAILED;
            node_uninit(node);
            return ret;
        }
    }

    if (node->cls->prefetch)
        node->state = NGLI_NODE_STATE_INITIALIZED;
    else
        node->state = NGLI_NODE_STATE_READY;

    return 0;
}

static int node_set_ctx(struct ngl_node *node, struct ngl_ctx *ctx, uint64_t traversal_id)
{
    if (node->traversal_id == traversal_id)
        return 0;
    node->traversal_id = traversal_id;

    for (size_t i = 0; i < node->children.count; i++) {
        struct ngl_node *child = node->children.data[i];
        int ret = node_set_ctx(child, ctx, traversal_id);
        if (ret < 0)
            return ret;
    }

    if (node->ctx && node->ctx != ctx) {
        LOG(ERROR, "%s already holds resources of another rendering context", node->label);
        return NGL_ERROR_INVALID_USAGE;
    }

    node->ctx = ctx;
    int ret = node_init(node);
    if (ret < 0) {
        /* node_init() severs the association itself when it tears the node down */
        if (node->state == NGLI_NODE_STATE_UNINITIALIZED)
            node->ctx = NULL;
        return ret;
    }

    return 0;
}

int ngli_node_set_ctx(struct ngl_node *node, struct ngl_ctx *ctx)
{
    return node_set_ctx(node, ctx, ngli_node_graph_new_traversal_id());
}

void ngli_node_get_rendertarget_layout(const struct ngl_node *node,
                                       struct ngpu_rendertarget_layout *rendertarget_layout)
{
    ngli_assert(node->prepared);
    *rendertarget_layout = node->prepared_rendertarget_layout;
    if (node->cls->get_rendertarget_layout)
        node->cls->get_rendertarget_layout(node, rendertarget_layout);
}

enum release_nodes {
    RELEASE_NODES_ALL,
    RELEASE_NODES_DETACHED,
};

static bool should_uninit_node(const struct ngl_node *node, enum release_nodes scope,
                               const bool *selected)
{
    switch (scope) {
    case RELEASE_NODES_ALL:
        return true;
    case RELEASE_NODES_DETACHED:
        return !node->scene && (!selected || selected[node->resource_index]);
    default:
        ngli_assert(0);
    }
}

/*
 * Uninitialize the nodes with resources held by the context.
 *
 * First pass:
 * Unprepare all selected nodes to release references to other nodes' resources,
 * such as buffers and textures bound by pipelines. These references must be
 * released before uninitializing any selected node. Registry order cannot
 * guarantee this: a child added live is registered after its parent.
 *
 * Second pass:
 * Uninitialize the selected nodes to free their remaining resources. Keep every
 * node bound to the context until all callbacks have returned, including
 * detached ancestors whose children may still call back during uninit.
 *
 * Third pass:
 * Unregister the uninitialized nodes and clear their context binding. Walk
 * backwards because unregistering moves the last entry into the removed slot.
 * That entry has already been visited, so no unvisited entries are skipped.
 */
static void ctx_uninit_nodes(struct ngl_ctx *s, enum release_nodes scope, const bool *selected)
{
    bool releasing = false;
    for (size_t i = 0; i < s->resource_nodes.count; i++) {
        struct ngl_node *node = s->resource_nodes.data[i];
        if (!should_uninit_node(node, scope, selected))
            continue;
        if (!releasing) {
            ngli_darray_clear(&s->bounding_box_nodes);
            ngli_darray_clear(&s->intersecting_nodes);
            releasing = true;
        }
        node_release(node);
        node_unprepare_self(node);
    }

    for (size_t i = s->resource_nodes.count; i > 0; i--) {
        struct ngl_node *node = s->resource_nodes.data[i - 1];
        if (should_uninit_node(node, scope, selected))
            node_uninit_state(node);
    }

    for (size_t i = s->resource_nodes.count; i > 0; i--) {
        struct ngl_node *node = s->resource_nodes.data[i - 1];
        if (node->state != NGLI_NODE_STATE_UNINITIALIZED)
            continue;
        /* The registry reference is about to be dropped */
        ngl_node_ref(node);
        ctx_unregister_node(s, node);
        node->ctx = NULL;
        ngl_node_unrefp(&node);
    }
}

void ngli_ctx_release_detached_resources(struct ngl_ctx *s)
{
    ctx_uninit_nodes(s, RELEASE_NODES_DETACHED, NULL);
}

struct select_detached_nodes_arg {
    uint64_t traversal_id;
    struct ngl_ctx *ctx;
    bool select;
    bool *selected;
};

static int select_detached_nodes(void *user_arg, struct ngl_node *parent, struct ngl_node *node)
{
    struct select_detached_nodes_arg *arg = user_arg;
    if (node->traversal_id == arg->traversal_id)
        return 0;
    node->traversal_id = arg->traversal_id;

    if (node->ctx == arg->ctx && !node->scene)
        arg->selected[node->resource_index] = arg->select;

    return ngli_node_graph_foreach_child(select_detached_nodes, arg, node);
}

static int select_detached_nodes_cb(struct ngl_ctx *ctx, void *user_arg)
{
    struct select_detached_nodes_arg arg = {
        .traversal_id = ngli_node_graph_new_traversal_id(),
        .ctx = ctx,
        .select = true,
        .selected = ngli_try_calloc(ctx->resource_nodes.count, sizeof(*arg.selected)),
    };
    if (!arg.selected)
        return NGL_ERROR_MEMORY;

    int ret = select_detached_nodes(&arg, NULL, user_arg);
    ngli_assert(ret == 0);

    /* Preserve dependencies of every initialized node outside the selection,
     * including other detached subgraphs. Each dependency is visited once. */
    arg.traversal_id = ngli_node_graph_new_traversal_id();
    arg.select = false;
    for (size_t i = 0; i < ctx->resource_nodes.count; i++) {
        if (arg.selected[i])
            continue;
        ret = select_detached_nodes(&arg, NULL, ctx->resource_nodes.data[i]);
        ngli_assert(ret == 0);
    }

    /* Keep the selection separate from traversal IDs: callbacks may traverse
     * nodes during cleanup. Registry indices stay fixed until unregistering. */
    ngpu_ctx_wait_idle(ctx->gpu_ctx);
    ctx_uninit_nodes(ctx, RELEASE_NODES_DETACHED, arg.selected);
    ngli_free(arg.selected);
    return 0;
}

int ngl_node_release_detached_resources(struct ngl_node *node)
{
    if (!node)
        return NGL_ERROR_INVALID_ARG;
    if (node->scene) {
        LOG(ERROR, "node (%s) is still associated with a scene", node->label);
        return NGL_ERROR_INVALID_USAGE;
    }

    struct ngl_ctx *ctx;
    const int ret = ngli_node_graph_resolve_ctx(node, &ctx);
    if (ret < 0)
        return ret;
    if (!ctx)
        return 0;
    return ngli_ctx_dispatch(ctx, select_detached_nodes_cb, node);
}

int ngl_node_holds_resources(const struct ngl_node *node)
{
    if (!node)
        return 0;
    return node->ctx != NULL;
}

int ngl_node_is_shareable(const struct ngl_node *node)
{
    if (!node)
        return 0;
    return NGLI_HAS_ALL_FLAGS(node->cls->flags, NGLI_NODE_FLAG_SHAREABLE);
}

void ngli_ctx_release_resources(struct ngl_ctx *s)
{
    ctx_uninit_nodes(s, RELEASE_NODES_ALL, NULL);
    ngli_assert(ngli_darray_is_empty(&s->resource_nodes));
}

int ngli_node_attach_ctx(struct ngl_node *node, struct ngl_ctx *ctx)
{
    const int ret = ngli_node_set_ctx(node, ctx);
    if (ret < 0)
        return ret;
    return ngli_node_prepare(node, &ctx->default_rendertarget_layout);
}

static bool rendertarget_layout_is_compatible(const struct ngpu_rendertarget_layout *a,
                                              const struct ngpu_rendertarget_layout *b)
{
    if (a->samples != b->samples || a->nb_colors != b->nb_colors)
        return false;
    for (size_t i = 0; i < a->nb_colors; i++) {
        if (memcmp(&a->colors[i], &b->colors[i], sizeof(*a->colors)))
            return false;
    }
    return memcmp(&a->depth_stencil, &b->depth_stencil, sizeof(a->depth_stencil)) == 0;
}

/*
 * State shared by all roots passed to ngli_node_prepare_nodes().
 * Nodes are visited once and prepared after their children. On failure,
 * successfully prepared nodes are unprepared in reverse order; resources
 * created by init are retained.
 */
struct prepare_ctx {
    struct ngl_ctx *ctx;
    uint64_t traversal_id;
    bool gpu_waited;
    struct ngli_node_darray prepared_nodes;
};

static int node_prepare_self(struct ngl_node *node,
                             struct prepare_ctx *prepare_ctx,
                             const struct ngpu_rendertarget_layout *layout)
{
    if (node->prepared)
        return 0;

    if (node->cls->prepare) {
        TRACE("PREPARE %s @ %p", node->label, node);
        const int ret = node->cls->prepare(node, layout);
        if (ret < 0) {
            LOG(ERROR, "preparing node %s failed: %s", node->label, NGLI_RET_STR(ret));
            if (node->cls->unprepare)
                node->cls->unprepare(node);
            return ret;
        }
    }

    node->prepared_rendertarget_layout = *layout;
    node->prepared = true;
    node->last_update_time = -1.;
    ngli_darray_push(&prepare_ctx->prepared_nodes, node);
    return 0;
}

static int node_prepare(struct ngl_node *node,
                        struct prepare_ctx *prepare_ctx,
                        const struct ngpu_rendertarget_layout *layout)
{
    if (node->traversal_id == prepare_ctx->traversal_id)
        return 0;
    node->traversal_id = prepare_ctx->traversal_id;
    ngli_assert(node->ctx == prepare_ctx->ctx);
    ngli_assert(node->state != NGLI_NODE_STATE_UNINITIALIZED);

    if (node->prepared && !rendertarget_layout_is_compatible(&node->prepared_rendertarget_layout, layout)) {
        if (node->cls->prepare && !(node->cls->flags & NGLI_NODE_FLAG_SHAREABLE)) {
            if (!prepare_ctx->gpu_waited) {
                ngpu_ctx_wait_idle(prepare_ctx->ctx->gpu_ctx);
                prepare_ctx->gpu_waited = true;
            }
            node_unprepare_self(node);
        } else {
            node->prepared_rendertarget_layout = *layout;
        }
    }

    struct ngpu_rendertarget_layout child_layout = *layout;
    if (node->cls->get_rendertarget_layout)
        node->cls->get_rendertarget_layout(node, &child_layout);

    /* Even a prepared container may have fresh children added while detached. */
    for (size_t i = 0; i < node->children.count; i++) {
        const int ret = node_prepare(node->children.data[i], prepare_ctx, &child_layout);
        if (ret < 0)
            return ret;
    }

    return node_prepare_self(node, prepare_ctx, layout);
}

int ngli_node_prepare_nodes(struct ngl_ctx *ctx, size_t nb_nodes, struct ngl_node *const *nodes,
                            const struct ngpu_rendertarget_layout *layout)
{
    struct prepare_ctx prepare_ctx = {
        .ctx = ctx,
        .traversal_id = ngli_node_graph_new_traversal_id(),
    };
    int ret = 0;
    for (size_t i = 0; i < nb_nodes; i++) {
        ret = node_prepare(nodes[i], &prepare_ctx, layout);
        if (ret < 0)
            break;
    }
    if (ret < 0) {
        while (!ngli_darray_is_empty(&prepare_ctx.prepared_nodes)) {
            struct ngl_node *node = *ngli_darray_pop(&prepare_ctx.prepared_nodes);
            node_unprepare_self(node);
        }
    }
    ngli_darray_reset(&prepare_ctx.prepared_nodes);
    return ret;
}

int ngli_node_prepare(struct ngl_node *node,
                      const struct ngpu_rendertarget_layout *layout)
{
    return ngli_node_prepare_nodes(node->ctx, 1, &node, layout);
}

int ngli_node_visit(struct ngl_node *node, bool is_active, double t, const struct ngli_prefetch_range *range)
{
    /*
     * If a node is inactive and meant to be, there is no need
     * to check for resources below as we can assume they were already released
     * as well (unless they're shared with another branch) by
     * honor_release_prefetch().
     * An invalidated path must be visited even if it was inactive: a live
     * edit may have moved an active descendant under it since the last visit.
     *
     * On the other hand, we cannot do the same if the node is active, because
     * we have to mark every node below for activity to prevent an early
     * release from another branch.
     */
    if (!is_active && !node->is_active && node->visit_time != -1.)
        return 0;

    /* A live switch can reactivate a released node at the same timestamp. */
    const int queue_node = node->visit_time != t || (is_active && !node->is_active);

    if (queue_node) {
        /*
         * If a node is active or is going to be activated but has already been
         * updated for that time previously, we need to force its update. This
         * scenario is rare but can happen with specific time sequences on time
         * filtered diamond-tree graphs.
         */
        if (is_active && node->last_update_time == t)
            node->last_update_time = -1.;
        /*
         * If we never passed through this node for that given time, the new
         * active state takes over to replace the one from a previous update.
         */
        node->is_active = is_active;
        node->visit_time = t;
        node->prefetch_time = -1.0;
        node->prefetch_delay = DBL_MAX;
        node->update_range = (struct ngli_timerange){INFINITY, -INFINITY};
    } else {
        /*
         * This is not the first time we come across that node, so if it's
         * needed in that part of the branch we mark it as active so it doesn't
         * get released.
         */
        node->is_active |= is_active;
    }

    if (is_active) {
        struct ngli_timerange update = range->update;
        if (range->render_time >= 0.0)
            update.start = update.end = range->render_time;
        node->update_range.start = NGLI_MIN(node->update_range.start, update.start);
        node->update_range.end = NGLI_MAX(node->update_range.end, update.end);
    }

    double prefetch_time, prefetch_delay;
    if (is_active && node->cls->prefetch &&
        ngli_timerange_get_prefetch_time(range, t, &node->ctx->loop_range,
                                         &prefetch_time, &prefetch_delay) &&
        prefetch_delay < node->prefetch_delay) {
        node->prefetch_time = prefetch_time;
        node->prefetch_delay = prefetch_delay;
    }

    if (node->cls->visit) {
        int ret = node->cls->visit(node, is_active, t, range);
        if (ret < 0)
            return ret;
    } else {
        struct ngli_node_darray *children_array = &node->children;
        struct ngl_node **children = children_array->data;
        for (size_t i = 0; i < children_array->count; i++) {
            struct ngl_node *child = children[i];
            int ret = ngli_node_visit(child, is_active, t, range);
            if (ret < 0)
                return ret;
        }
    }

    /* Insert children (leaves) first */
    if (queue_node &&
        (node->cls->prefetch || node->cls->release) &&
        ngli_darray_try_push(&node->ctx->activitycheck_nodes, node) < 0)
        return NGL_ERROR_MEMORY;

    return 0;
}

static int node_prefetch(struct ngl_node *node)
{
    if (node->state == NGLI_NODE_STATE_READY)
        return 0;

    if (node->cls->prefetch) {
        TRACE("PREFETCH %s @ %p", node->label, node);
        int ret = node->cls->prefetch(node);
        if (ret < 0) {
            LOG(ERROR, "prefetching node %s failed: %s", node->label, NGLI_RET_STR(ret));
            node->visit_time = -1.;
            if (node->cls->release) {
                LOG(VERBOSE, "RELEASE %s @ %p", node->label, node);
                node->cls->release(node);
            }
            return ret;
        }
    }
    node->state = NGLI_NODE_STATE_READY;

    return 0;
}

int ngli_node_honor_release_prefetch(struct ngl_node *scene, double t)
{
    /* Build a new list of activity checks nodes */
    struct ngli_node_darray *nodes_array = &scene->ctx->activitycheck_nodes;
    ngli_darray_clear(nodes_array);
    const struct ngli_prefetch_range range = {.update = {0.0, INFINITY}, .render_time = -1.0};
    int ret = ngli_node_visit(scene, true, t, &range);
    if (ret < 0)
        return ret;

    struct ngl_node **nodes = nodes_array->data;

    /* Release nodes starting from the parents (root) down to the children (leaves) */
    for (size_t i = 0; i < nodes_array->count; i++) {
        struct ngl_node *node = nodes[nodes_array->count - i - 1];
        if (!node->is_active || node->force_release_prefetch) {
            node_release(node);
            node->force_release_prefetch = false;
        }
    }

    /* Prefetch nodes starting from the children (leaves) up to the parents (root) */
    for (size_t i = 0; i < nodes_array->count; i++) {
        struct ngl_node *node = nodes[i];
        if (node->is_active) {
            ret = node_prefetch(node);
            if (ret < 0)
                return ret;
        }
    }

    return 0;
}

int ngli_node_update(struct ngl_node *node, double t)
{
    ngli_assert(node->state == NGLI_NODE_STATE_READY);
    if (node->cls->update) {
        if (node->last_update_time != t) {
            TRACE("UPDATE %s @ %p with t=%g", node->label, node, t);
            int ret = node->cls->update(node, t);
            if (ret < 0) {
                LOG(ERROR, "updating node %s failed: %s", node->label, NGLI_RET_STR(ret));
                return ret;
            }
            node->last_update_time = t;
        } else {
            TRACE("%s already updated for t=%g, skip it", node->label, t);
        }
    }

    return 0;
}

int ngli_node_update_children(struct ngl_node *node, double t)
{
    for (size_t i = 0; i < node->children.count; i++) {
        struct ngl_node *child = node->children.data[i];
        int ret = ngli_node_update(child, t);
        if (ret < 0)
            return ret;
    }
    return 0;
}

void *ngli_node_get_data_ptr(const struct ngl_node *var_node, const void *data_fallback)
{
    if (!var_node)
        return (void *)data_fallback;
    ngli_assert(var_node->cls->category == NGLI_NODE_CATEGORY_VARIABLE);
    struct variable_info *var = var_node->priv_data;
    return var->data;
}

void ngli_node_pre_draw(struct ngl_node *node)
{
    if (!node->is_active)
        return;
    if (node->cls->pre_draw)
        node->cls->pre_draw(node);
    else
        ngli_node_pre_draw_children(node);
}

void ngli_node_pre_draw_children(struct ngl_node *node)
{
    for (size_t i = 0; i < node->children.count; i++) {
        struct ngl_node *child = node->children.data[i];
        ngli_node_pre_draw(child);
    }
}

void ngli_node_draw_children(struct ngl_node *node)
{
    for (size_t i = 0; i < node->children.count; i++) {
        struct ngl_node *child = node->children.data[i];
        ngli_node_draw(child);
    }
}

static bool has_bounding_box(const struct ngl_node *node)
{
    return NGLI_HAS_ALL_FLAGS(node->cls->flags, NGLI_NODE_FLAG_2D);
}

struct aabb ngli_node_compute_children_bounding_box(struct ngl_node *const *children, size_t nb_children)
{
    struct aabb aabb = NGLI_AABB_EMPTY;
    for (size_t i = 0; i < nb_children; i++) {
        const struct ngl_node *child = children[i];
        if (!has_bounding_box(child))
            continue;
        const struct ngli_node2d_info *child_info = child->priv_data;
        aabb = ngli_aabb_union(&aabb, &child_info->screen_aabb);
    }
    return aabb;
}

float ngli_node_compute_children_effect_margin(struct ngl_node *const *children, size_t nb_children)
{
    float effect_margin = 0.f;
    for (size_t i = 0; i < nb_children; i++) {
        const struct ngl_node *child = children[i];
        if (!has_bounding_box(child))
            continue;
        const struct ngli_node2d_info *child_info = child->priv_data;
        if (child_info->screen_aabb.extent[0] < 0.f || child_info->screen_aabb.extent[1] < 0.f)
            continue;
        effect_margin = NGLI_MAX(effect_margin, child_info->effect_margin);
    }
    return effect_margin;
}

void ngli_node_draw(struct ngl_node *node)
{
    if (node->cls->draw) {
        TRACE("DRAW %s @ %p", node->label, node);
        node->cls->draw(node);
    }

    if (has_bounding_box(node))
        ngli_darray_try_push(&node->ctx->bounding_box_nodes, node);
}

int ngli_node_check_params_sanity(const struct ngl_node *node)
{
    const uint8_t *base_ptr = node->opts;
    const struct node_param *par = node->cls->params;

    /* Identity, Time and PathKeyClose declare none */
    if (!par)
        return 0;

    while (par->key) {
        const void *p = base_ptr + par->offset;
        if (par->flags & NGLI_PARAM_FLAG_NON_NULL) {
            if (par->type == NGLI_PARAM_TYPE_NODELIST) {
                const struct ngli_node_darray *list = p;
                if (ngli_darray_is_empty(list)) {
                    LOG(ERROR, "%s: %s parameter can not be empty", node->label, par->key);
                    return NGL_ERROR_INVALID_ARG;
                }
            } else if (!*(uint8_t **)p) {
                LOG(ERROR, "%s: %s parameter can not be null", node->label, par->key);
                return NGL_ERROR_INVALID_ARG;
            }
        }
        par++;
    }

    return 0;
}

const struct node_param *ngli_node_param_find(const struct ngl_node *node, const char *key,
                                              uint8_t **base_ptrp)
{
    const struct node_param *par = ngli_params_find(ngli_base_node_params, key);
    const uint8_t *base_ptr = (const uint8_t *)node;

    if (!par) {
        par = ngli_params_find(node->cls->params, key);
        base_ptr = node->opts;
    }
    if (base_ptrp)
        *base_ptrp = (uint8_t *)base_ptr;
    if (!par)
        LOG(ERROR, "parameter %s not found in %s", key, node->cls->name);
    return par;
}

int ngli_node_param_notify(struct ngl_node *node, const struct node_param *par)
{
    if (!node->ctx)
        return 0;
    if (par->update_func) {
        int ret = par->update_func(node);
        if (ret < 0)
            return ret;
    }
    ngli_node_invalidate_branch(node);
    return 0;
}

struct node_param_update_arg {
    struct ngl_node *node;
    const struct node_param *par;
};

static int node_param_update_cb(struct ngl_ctx *ctx, void *arg)
{
    const struct node_param_update_arg *a = arg;
    return ngli_node_param_notify(a->node, a->par);
}

int ngli_node_check_not_traversing(const struct ngl_node *node)
{
    /* Ancestors and unvisited siblings are scene-associated before they are
     * initialized. They must already be protected from initialization callbacks. */
    const struct ngl_ctx *ctx = node->ctx;
    if (!ctx && node->scene)
        ctx = node->scene->ctx;
    if (ctx && ctx->in_node_callbacks) {
        LOG(ERROR, "%s can not be changed from a node callback, "
            "nor while the graph is being updated or drawn", node->label);
        return NGL_ERROR_INVALID_USAGE;
    }
    return 0;
}

static int node_param_is_update_allowed(const struct ngl_node *node, const struct node_param *par)
{
    int ret = ngli_node_check_not_traversing(node);
    if (ret < 0)
        return ret;

    if (!node->ctx)
        return 0;

    if (!(par->flags & NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE)) {
        LOG(ERROR, "%s.%s can not be live changed", node->label, par->key);
        return NGL_ERROR_INVALID_USAGE;
    }

    if (par->flags & NGLI_PARAM_FLAG_ALLOW_NODE) {
        const uint8_t *base_ptr = (const uint8_t *)node->opts + par->offset;
        const struct ngl_node *child = *(const struct ngl_node *const *)base_ptr;
        if (child) {
            LOG(ERROR, "%s.%s can not be live changed because it is associated with a node", child->label, par->key);
            return NGL_ERROR_INVALID_USAGE;
        }
    }

    return 0;
}

static int node_param_is_node_list_update_allowed(const struct ngl_node *node, const struct node_param *par)
{
    if (par->type != NGLI_PARAM_TYPE_NODELIST) {
        LOG(ERROR, "%s.%s is not a node list", node->label, par->key);
        return NGL_ERROR_INVALID_ARG;
    }

    int ret = ngli_node_check_not_traversing(node);
    if (ret < 0)
        return ret;

    if ((node->scene || node->ctx) && !(par->flags & NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE)) {
        LOG(ERROR, "%s.%s can not be edited once the graph is associated with a scene "
            "or a rendering context", node->label, par->key);
        return NGL_ERROR_INVALID_USAGE;
    }

    return 0;
}

int ngl_node_param_add_nodes(struct ngl_node *node, const char *key,
                             size_t nb_nodes, struct ngl_node **nodes)
{
    const struct node_param *par = ngli_node_param_find(node, key, NULL);
    if (!par)
        return NGL_ERROR_NOT_FOUND;

    int ret = node_param_is_node_list_update_allowed(node, par);
    if (ret < 0)
        return ret;

    return ngli_node_graph_edit_add_children(node, par, nb_nodes, nodes);
}

int ngl_node_param_insert_nodes(struct ngl_node *node, const char *key,
                                size_t index, size_t nb_nodes, struct ngl_node **nodes)
{
    const struct node_param *par = ngli_node_param_find(node, key, NULL);
    if (!par)
        return NGL_ERROR_NOT_FOUND;

    int ret = node_param_is_node_list_update_allowed(node, par);
    if (ret < 0)
        return ret;

    return ngli_node_graph_edit_insert_children(node, par, index, nb_nodes, nodes);
}

int ngl_node_param_remove_nodes(struct ngl_node *node, const char *key,
                                size_t nb_nodes, struct ngl_node **nodes)
{
    const struct node_param *par = ngli_node_param_find(node, key, NULL);
    if (!par)
        return NGL_ERROR_NOT_FOUND;

    int ret = node_param_is_node_list_update_allowed(node, par);
    if (ret < 0)
        return ret;

    return ngli_node_graph_edit_remove_children(node, par, nb_nodes, nodes);
}

int ngl_node_param_add_f64s(struct ngl_node *node, const char *key,
                            size_t nb_f64s, double *f64s)
{
    uint8_t *base_ptr;
    const struct node_param *par = ngli_node_param_find(node, key, &base_ptr);
    if (!par)
        return NGL_ERROR_NOT_FOUND;

    if (par->type != NGLI_PARAM_TYPE_F64LIST) {
        LOG(ERROR, "%s.%s is not a double list", node->label, key);
        return NGL_ERROR_INVALID_ARG;
    }

    int ret = node_param_is_update_allowed(node, par);
    if (ret < 0)
        return ret;

    uint8_t *dstp = base_ptr + par->offset;
    ret = ngli_params_add_f64s(dstp, par, nb_f64s, f64s);
    if (ret < 0) {
        LOG(ERROR, "unable to add elements to %s.%s", node->label, key);
        return ret;
    }

    if (!nb_f64s)
        return 0;

    struct node_param_update_arg arg = { .node = node, .par = par };
    return node_param_update_cb(node->ctx, &arg);
}

int ngl_node_param_add_u32s(struct ngl_node *node, const char *key,
                            size_t nb_u32s, const uint32_t *u32s)
{
    uint8_t *base_ptr;
    const struct node_param *par = ngli_node_param_find(node, key, &base_ptr);
    if (!par)
        return NGL_ERROR_NOT_FOUND;

    if (par->type != NGLI_PARAM_TYPE_U32LIST) {
        LOG(ERROR, "%s.%s is not an unsigned integer list", node->label, key);
        return NGL_ERROR_INVALID_ARG;
    }

    int ret = node_param_is_update_allowed(node, par);
    if (ret < 0)
        return ret;

    uint8_t *dstp = base_ptr + par->offset;
    ret = ngli_params_add_u32s(dstp, par, nb_u32s, u32s);
    if (ret < 0) {
        LOG(ERROR, "unable to add elements to %s.%s", node->label, key);
        return ret;
    }

    if (!nb_u32s)
        return 0;

    struct node_param_update_arg arg = { .node = node, .par = par };
    return node_param_update_cb(node->ctx, &arg);
}

int ngl_node_param_swap_elem(struct ngl_node *node, const char *key,
                             size_t from, size_t to)
{
    uint8_t *base_ptr;
    const struct node_param *par = ngli_node_param_find(node, key, &base_ptr);
    if (!par)
        return NGL_ERROR_NOT_FOUND;

    if (par->type == NGLI_PARAM_TYPE_NODELIST) {
        int ret = node_param_is_node_list_update_allowed(node, par);
        if (ret < 0)
            return ret;
        return ngli_node_graph_edit_swap_children(node, par, from, to);
    }
    if (par->type == NGLI_PARAM_TYPE_F64LIST || par->type == NGLI_PARAM_TYPE_U32LIST) {
        int ret = node_param_is_update_allowed(node, par);
        if (ret < 0)
            return ret;
        ret = ngli_params_swap_elem(base_ptr, par, from, to);
        if (ret < 0) {
            LOG(ERROR, "unable to swap elements in %s.%s", node->label, key);
            return ret;
        }
        if (from == to)
            return 0;
        struct node_param_update_arg arg = { .node = node, .par = par };
        return node_param_update_cb(node->ctx, &arg);
    }

    LOG(ERROR, "%s.%s is not a list", node->label, key);
    return NGL_ERROR_INVALID_ARG;
}

int ngl_node_param_move_elem(struct ngl_node *node, const char *key,
                             size_t from, size_t to)
{
    uint8_t *base_ptr;
    const struct node_param *par = ngli_node_param_find(node, key, &base_ptr);
    if (!par)
        return NGL_ERROR_NOT_FOUND;

    if (par->type == NGLI_PARAM_TYPE_NODELIST) {
        int ret = node_param_is_node_list_update_allowed(node, par);
        if (ret < 0)
            return ret;
        return ngli_node_graph_edit_move_child(node, par, from, to);
    }
    if (par->type == NGLI_PARAM_TYPE_F64LIST || par->type == NGLI_PARAM_TYPE_U32LIST) {
        int ret = node_param_is_update_allowed(node, par);
        if (ret < 0)
            return ret;
        ret = ngli_params_move_elem(base_ptr, par, from, to);
        if (ret < 0) {
            LOG(ERROR, "unable to move an element in %s.%s", node->label, key);
            return ret;
        }
        if (from == to)
            return 0;
        struct node_param_update_arg arg = { .node = node, .par = par };
        return node_param_update_cb(node->ctx, &arg);
    }

    LOG(ERROR, "%s.%s is not a list", node->label, key);
    return NGL_ERROR_INVALID_ARG;
}

static void invalidate_branch(struct ngl_node *node, uint64_t traversal_id)
{
    if (node->traversal_id == traversal_id)
        return;
    node->traversal_id = traversal_id;

    node->visit_time = -1.;
    node->last_update_time = -1;
    if (node->cls->invalidate)
        node->cls->invalidate(node);
    for (size_t i = 0; i < node->parents.count; i++)
        invalidate_branch(node->parents.data[i], traversal_id);
}

void ngli_node_invalidate_branch(struct ngl_node *node)
{
    invalidate_branch(node, ngli_node_graph_new_traversal_id());
}

/* Update the node again at the next update, even at the same time (see ngl_needs_redraw()) */
void ngli_node_set_pending(struct ngl_node *node)
{
    if (node->pending)
        return;
    ngli_darray_push(&node->ctx->pending_nodes, node);
    node->pending = true;
}

static int node_param_update(struct ngl_node *node, const struct node_param *par)
{
    if (node->scene && par->flags & NGLI_PARAM_FLAG_FILEPATH)
        ngli_scene_update_filepath_ref(node, par);

    if (!node->ctx)
        return 0;

    struct node_param_update_arg arg = { .node = node, .par = par };
    return ngli_ctx_dispatch(node->ctx, node_param_update_cb, &arg);
}

#define FORWARD_TO_PARAM(type, ...)                                     \
    int ret;                                                            \
    uint8_t *base_ptr;                                                  \
    const struct node_param *par =                                      \
        ngli_node_param_find(node, key, &base_ptr);                     \
    if (!par)                                                           \
        return NGL_ERROR_NOT_FOUND;                                     \
    uint8_t *dst = base_ptr + par->offset;                              \
    if ((ret = node_param_is_update_allowed(node, par)) < 0 ||          \
        (ret = ngli_params_set_##type(dst, par, __VA_ARGS__)) < 0 ||    \
        (ret = node_param_update(node, par)) < 0)                       \
        return ret;                                                     \
    return 0

int ngl_node_param_set_bool(struct ngl_node *node, const char *key, int value)
{
    FORWARD_TO_PARAM(bool, value);
}

int ngl_node_param_set_data(struct ngl_node *node, const char *key, size_t size, const void *data)
{
    FORWARD_TO_PARAM(data, size, data);
}

int ngl_node_param_set_f32(struct ngl_node *node, const char *key, float value)
{
    FORWARD_TO_PARAM(f32, value);
}

int ngl_node_param_set_f64(struct ngl_node *node, const char *key, double value)
{
    FORWARD_TO_PARAM(f64, value);
}

int ngl_node_param_set_flags(struct ngl_node *node, const char *key, const char *value)
{
    FORWARD_TO_PARAM(flags, value);
}

int ngl_node_param_set_i32(struct ngl_node *node, const char *key, int32_t value)
{
    FORWARD_TO_PARAM(i32, value);
}

int ngl_node_param_set_ivec2(struct ngl_node *node, const char *key, const int32_t *value)
{
    FORWARD_TO_PARAM(ivec2, value);
}

int ngl_node_param_set_ivec3(struct ngl_node *node, const char *key, const int32_t *value)
{
    FORWARD_TO_PARAM(ivec3, value);
}

int ngl_node_param_set_ivec4(struct ngl_node *node, const char *key, const int32_t *value)
{
    FORWARD_TO_PARAM(ivec4, value);
}

int ngl_node_param_set_mat4(struct ngl_node *node, const char *key, const float *value)
{
    FORWARD_TO_PARAM(mat4, value);
}

int ngl_node_param_set_node(struct ngl_node *node, const char *key, struct ngl_node *value)
{
    if (node->ctx) {
        LOG(ERROR, "%s.%s node can not be live changed", node->label, key);
        return NGL_ERROR_INVALID_USAGE;
    }
    if (node->scene) {
        LOG(ERROR, "the structure of the graph cannot be changed after being associated with a scene");
        return NGL_ERROR_INVALID_USAGE;
    }
    FORWARD_TO_PARAM(node, value);
}

int ngl_node_param_set_rational(struct ngl_node *node, const char *key, int32_t num, int32_t den)
{
    FORWARD_TO_PARAM(rational, num, den);
}

int ngl_node_param_set_select(struct ngl_node *node, const char *key, const char *value)
{
    FORWARD_TO_PARAM(select, value);
}

int ngl_node_param_set_str(struct ngl_node *node, const char *key, const char *value)
{
    FORWARD_TO_PARAM(str, value);
}

int ngl_node_param_set_u32(struct ngl_node *node, const char *key, const uint32_t value)
{
    FORWARD_TO_PARAM(u32, value);
}

int ngl_node_param_set_uvec2(struct ngl_node *node, const char *key, const uint32_t *value)
{
    FORWARD_TO_PARAM(uvec2, value);
}

int ngl_node_param_set_uvec3(struct ngl_node *node, const char *key, const uint32_t *value)
{
    FORWARD_TO_PARAM(uvec3, value);
}

int ngl_node_param_set_uvec4(struct ngl_node *node, const char *key, const uint32_t *value)
{
    FORWARD_TO_PARAM(uvec4, value);
}

int ngl_node_param_set_vec2(struct ngl_node *node, const char *key, const float *value)
{
    FORWARD_TO_PARAM(vec2, value);
}

int ngl_node_param_set_vec3(struct ngl_node *node, const char *key, const float *value)
{
    FORWARD_TO_PARAM(vec3, value);
}

int ngl_node_param_set_vec4(struct ngl_node *node, const char *key, const float *value)
{
    FORWARD_TO_PARAM(vec4, value);
}

int ngl_node_param_set_dict(struct ngl_node *node, const char *key, const char *name, struct ngl_node *value)
{
    if (node->scene) {
        LOG(ERROR, "the nodes graph cannot be extended after being associated with a scene");
        return NGL_ERROR_INVALID_USAGE;
    }
    FORWARD_TO_PARAM(dict, name, value);
}

int ngl_node_get_type(struct ngl_node *node, uint32_t *type)
{
    if (!node)
        return NGL_ERROR_INVALID_ARG;

    *type = node->cls->id;

    return 0;
}

const char *ngl_node_get_type_name(const struct ngl_node *node)
{
    if (!node || !node->cls)
        return NULL;

    return node->cls->name;
}

int ngl_node_get_label(struct ngl_node *node, const char **label)
{
    if (!node)
        return NGL_ERROR_INVALID_ARG;

    *label = node->label;

    return 0;
}

static int collect_child(void *user_arg, struct ngl_node *parent, struct ngl_node *child)
{
    struct ngli_node_darray *children = user_arg;
    return ngli_darray_try_push(children, child);
}

int ngl_node_get_children(const struct ngl_node *node,
                          struct ngl_node ***childrenp, size_t *nb_childrenp)
{
    *childrenp = NULL;
    *nb_childrenp = 0;

    if (!node || !node->cls || !node->cls->params)
        return 0;

    struct ngli_node_darray children = {0};
    const int ret = ngli_node_graph_foreach_child(collect_child, &children, (struct ngl_node *)node);
    if (ret < 0) {
        ngli_darray_reset(&children);
        return ret;
    }

    *childrenp = children.data;
    *nb_childrenp = children.count;
    return 0;
}

void ngl_node_children_freep(struct ngl_node ***childrenp)
{
    ngli_freep(childrenp);
}

int ngl_node_get_params_info(const struct ngl_node *node,
                             const struct ngl_param_info **infosp,
                             size_t *nb_infosp)
{
    *infosp = NULL;
    *nb_infosp = 0;

    if (!node || !node->cls || !node->cls->params)
        return 0;

    size_t count = 0;
    const struct node_param *par = node->cls->params;
    while (par[count].key)
        count++;

    if (!count)
        return 0;

    struct ngl_param_info *infos = ngli_try_calloc(count, sizeof(*infos));
    if (!infos)
        return NGL_ERROR_MEMORY;

    for (size_t i = 0; i < count; i++) {
        infos[i].key               = par[i].key;
        infos[i].type              = (enum ngl_param_type)par[i].type;
        infos[i].allow_live_change = NGLI_HAS_ALL_FLAGS(par[i].flags, NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE);
        infos[i].allow_node        = par[i].type == NGLI_PARAM_TYPE_NODE
                                  || NGLI_HAS_ALL_FLAGS(par[i].flags, NGLI_PARAM_FLAG_ALLOW_NODE);
        infos[i].desc              = par[i].desc;

        if (par[i].choices) {
            size_t nb_choices = 0;
            while (par[i].choices->consts[nb_choices].key)
                nb_choices++;

            const char **choice_names = ngli_try_calloc(nb_choices + 1, sizeof(*choice_names));
            if (!choice_names) {
                ngl_node_params_info_freep((const struct ngl_param_info **)&infos, i);
                return NGL_ERROR_MEMORY;
            }
            for (size_t j = 0; j < nb_choices; j++)
                choice_names[j] = par[i].choices->consts[j].key;
            choice_names[nb_choices] = NULL;
            infos[i].choices = choice_names;
        }
    }

    *infosp = infos;
    *nb_infosp = count;
    return 0;
}

void ngl_node_params_info_freep(const struct ngl_param_info **infosp, size_t nb_infos)
{
    if (!infosp || !*infosp)
        return;
    struct ngl_param_info *infos = (struct ngl_param_info *)*infosp;
    for (size_t i = 0; i < nb_infos; i++)
        ngli_freep((const char ***)&infos[i].choices);
    ngli_freep((struct ngl_param_info **)infosp);
}

#define FORWARD_TO_PARAM_GET(type, ...)                  \
    uint8_t *base_ptr;                                   \
    const struct node_param *par =                       \
        ngli_node_param_find(node, key, &base_ptr);      \
    if (!par)                                            \
        return NGL_ERROR_NOT_FOUND;                      \
    const uint8_t *src = base_ptr + par->offset;         \
    return ngli_params_get_##type(src, par, __VA_ARGS__)

int ngl_node_param_get_bool(struct ngl_node *node, const char *key, int *value)
{
    FORWARD_TO_PARAM_GET(bool, value);
}

int ngl_node_param_get_f32(struct ngl_node *node, const char *key, float *value)
{
    FORWARD_TO_PARAM_GET(f32, value);
}

int ngl_node_param_get_f64(struct ngl_node *node, const char *key, double *value)
{
    FORWARD_TO_PARAM_GET(f64, value);
}

int ngl_node_param_get_flags(struct ngl_node *node, const char *key, const char **value)
{
    FORWARD_TO_PARAM_GET(flags, value);
}

int ngl_node_param_get_i32(struct ngl_node *node, const char *key, int32_t *value)
{
    FORWARD_TO_PARAM_GET(i32, value);
}

int ngl_node_param_get_ivec2(struct ngl_node *node, const char *key, int32_t *value)
{
    FORWARD_TO_PARAM_GET(ivec2, value);
}

int ngl_node_param_get_ivec3(struct ngl_node *node, const char *key, int32_t *value)
{
    FORWARD_TO_PARAM_GET(ivec3, value);
}

int ngl_node_param_get_ivec4(struct ngl_node *node, const char *key, int32_t *value)
{
    FORWARD_TO_PARAM_GET(ivec4, value);
}

int ngl_node_param_get_mat4(struct ngl_node *node, const char *key, float *value)
{
    FORWARD_TO_PARAM_GET(mat4, value);
}

int ngl_node_param_get_node(struct ngl_node *node, const char *key, struct ngl_node **value)
{
    FORWARD_TO_PARAM_GET(node, value);
}

int ngl_node_param_get_rational(struct ngl_node *node, const char *key, int32_t *num, int32_t *den)
{
    FORWARD_TO_PARAM_GET(rational, num, den);
}

int ngl_node_param_get_select(struct ngl_node *node, const char *key, const char **value)
{
    FORWARD_TO_PARAM_GET(select, value);
}

int ngl_node_param_get_str(struct ngl_node *node, const char *key, const char **value)
{
    FORWARD_TO_PARAM_GET(str, value);
}

int ngl_node_param_get_u32(struct ngl_node *node, const char *key, uint32_t *value)
{
    FORWARD_TO_PARAM_GET(u32, value);
}

int ngl_node_param_get_uvec2(struct ngl_node *node, const char *key, uint32_t *value)
{
    FORWARD_TO_PARAM_GET(uvec2, value);
}

int ngl_node_param_get_uvec3(struct ngl_node *node, const char *key, uint32_t *value)
{
    FORWARD_TO_PARAM_GET(uvec3, value);
}

int ngl_node_param_get_uvec4(struct ngl_node *node, const char *key, uint32_t *value)
{
    FORWARD_TO_PARAM_GET(uvec4, value);
}

int ngl_node_param_get_vec2(struct ngl_node *node, const char *key, float *value)
{
    FORWARD_TO_PARAM_GET(vec2, value);
}

int ngl_node_param_get_vec3(struct ngl_node *node, const char *key, float *value)
{
    FORWARD_TO_PARAM_GET(vec3, value);
}

int ngl_node_param_get_vec4(struct ngl_node *node, const char *key, float *value)
{
    FORWARD_TO_PARAM_GET(vec4, value);
}

NGL_API int ngl_node_get_bounding_box(struct ngl_node *node, struct ngl_bounding_box *box)
{
    if (!node)
        return NGL_ERROR_INVALID_ARG;

    if (!has_bounding_box(node))
        return NGL_ERROR_INVALID_ARG;

    const struct ngli_node2d_info *info = node->priv_data;

    memset(box, 0, sizeof(*box));
    memcpy(box->center, info->screen_aabb.center, sizeof(box->center));
    memcpy(box->extent, info->screen_aabb.extent, sizeof(box->extent));

    return 0;
}

NGL_API int ngl_node_get_global_transform_matrix(struct ngl_node *node, float *matrix)
{
    if (!node || !matrix)
        return NGL_ERROR_INVALID_ARG;

    if (!has_bounding_box(node))
        return NGL_ERROR_INVALID_ARG;

    const struct ngli_node2d_info *info = node->priv_data;
    memcpy(matrix, info->transform_matrix.m, sizeof(info->transform_matrix.m));

    return 0;
}

NGL_API int ngl_node_get_global_position(struct ngl_node *node, float *position)
{
    if (!node || !position)
        return NGL_ERROR_INVALID_ARG;

    if (!has_bounding_box(node))
        return NGL_ERROR_INVALID_ARG;

    const struct ngli_node2d_info *info = node->priv_data;
    const float *m = info->transform_matrix.m;
    position[0] = m[12];
    position[1] = m[13];

    return 0;
}

NGL_API int ngl_node_get_global_rotation(struct ngl_node *node, float *rotation)
{
    if (!node || !rotation)
        return NGL_ERROR_INVALID_ARG;

    if (!has_bounding_box(node))
        return NGL_ERROR_INVALID_ARG;

    const struct ngli_node2d_info *info = node->priv_data;
    const float *m = info->transform_matrix.m;
    *rotation = NGLI_RAD2DEG(atan2f(m[1], m[0]));

    return 0;
}

NGL_API int ngl_node_get_global_scale(struct ngl_node *node, float *scale)
{
    if (!node || !scale)
        return NGL_ERROR_INVALID_ARG;

    if (!has_bounding_box(node))
        return NGL_ERROR_INVALID_ARG;

    const struct ngli_node2d_info *info = node->priv_data;
    const float *m = info->transform_matrix.m;
    scale[0] = sqrtf(m[0] * m[0] + m[1] * m[1]);
    scale[1] = sqrtf(m[4] * m[4] + m[5] * m[5]);

    return 0;
}

static void duplicate_hmap_free(void *user_arg, void *data)
{
    struct ngl_node *node = data;
    ngl_node_unrefp(&node);
}

static struct ngl_node *duplicate_node(struct hmap *dupmap, const struct ngl_node *node, uint32_t flags)
{
    if (!(flags & NGL_NODE_DUPLICATE_RESOURCES) && (node->cls->flags & NGLI_NODE_FLAG_SHAREABLE))
        return ngl_node_ref((struct ngl_node *)node);

    /* Check if this node was already duplicated */
    const uint64_t key = (uint64_t)(uintptr_t)node;
    struct ngl_node *dup = ngli_hmap_get_u64(dupmap, key);
    if (dup)
        return ngl_node_ref(dup);

    dup = node_create(node->cls);
    if (!dup)
        return NULL;

    int ret = ngli_hmap_try_set_u64(dupmap, key, dup);
    if (ret < 0)
        goto fail;

    /* Free the default label set by node_create() */
    ngli_freep(&dup->label);

    /* Copy label */
    dup->label = ngli_strdup(node->label);
    if (!dup->label)
        goto fail;

    /* Copy all parameters */
    const struct node_param *par = node->cls->params;
    if (par) {
        while (par->key) {
            const uint8_t *src_base = node->opts;
            uint8_t *dst_base = dup->opts;
            const uint8_t *srcp = src_base + par->offset;
            uint8_t *dstp = dst_base + par->offset;

            if (par->flags & NGLI_PARAM_FLAG_ALLOW_NODE) {
                /* Layout: [node_ptr][scalar_value] at offset */
                const struct ngl_node *src_node = *(const struct ngl_node *const *)srcp;
                if (src_node) {
                    struct ngl_node *dup_child = duplicate_node(dupmap, src_node, flags);
                    if (!dup_child)
                        goto fail;
                    memcpy(dstp, &dup_child, sizeof(struct ngl_node *));
                }
                /* Copy the scalar value after the node pointer */
                const size_t scalar_offset = sizeof(struct ngl_node *);
                memcpy(dstp + scalar_offset, srcp + scalar_offset,
                       ngli_params_get_type_specs(par->type)->size);
            } else {
                switch (par->type) {
                case NGLI_PARAM_TYPE_NODE: {
                    const struct ngl_node *src_child = *(const struct ngl_node *const *)srcp;
                    if (src_child) {
                        struct ngl_node *dup_child = duplicate_node(dupmap, src_child, flags);
                        if (!dup_child)
                            goto fail;
                        memcpy(dstp, &dup_child, sizeof(struct ngl_node *));
                    }
                    break;
                }
                case NGLI_PARAM_TYPE_NODELIST: {
                    const struct ngli_node_darray *src_array = (const struct ngli_node_darray *)srcp;
                    struct ngli_node_darray *dst_array = (struct ngli_node_darray *)dstp;
                    if (src_array->count) {
                        ret = ngli_darray_try_reserve(dst_array, src_array->count);
                        if (ret < 0)
                            goto fail;
                        for (size_t i = 0; i < src_array->count; i++) {
                            struct ngl_node *dst_elem = duplicate_node(dupmap, src_array->data[i], flags);
                            if (!dst_elem)
                                goto fail;
                            dst_array->data[dst_array->count++] = dst_elem;
                        }
                    }
                    break;
                }
                case NGLI_PARAM_TYPE_F64LIST: {
                    const struct ngli_f64_darray *src_array = (const struct ngli_f64_darray *)srcp;
                    struct ngli_f64_darray *dst_array = (struct ngli_f64_darray *)dstp;
                    if (src_array->count) {
                        ret = ngli_darray_try_reserve(dst_array, src_array->count);
                        if (ret < 0)
                            goto fail;
                        memcpy(dst_array->data, src_array->data, src_array->count * sizeof(*src_array->data));
                        dst_array->count = src_array->count;
                    }
                    break;
                }
                case NGLI_PARAM_TYPE_U32LIST: {
                    const struct ngli_u32_darray *src_array = (const struct ngli_u32_darray *)srcp;
                    struct ngli_u32_darray *dst_array = (struct ngli_u32_darray *)dstp;
                    if (src_array->count) {
                        ret = ngli_darray_try_reserve(dst_array, src_array->count);
                        if (ret < 0)
                            goto fail;
                        memcpy(dst_array->data, src_array->data, src_array->count * sizeof(*src_array->data));
                        dst_array->count = src_array->count;
                    }
                    break;
                }
                case NGLI_PARAM_TYPE_NODEDICT: {
                    const struct hmap *src_hmap = *(const struct hmap *const *)srcp;
                    if (src_hmap) {
                        struct hmap *dst_hmap = ngli_hmap_try_create(NGLI_HMAP_TYPE_STR);
                        if (!dst_hmap)
                            goto fail;
                        ngli_hmap_set_free_func(dst_hmap, duplicate_hmap_free, NULL);
                        const struct hmap_entry *entry = NULL;
                        while ((entry = ngli_hmap_next(src_hmap, entry))) {
                            struct ngl_node *dup_child = duplicate_node(dupmap, entry->data, flags);
                            if (!dup_child) {
                                ngli_hmap_freep(&dst_hmap);
                                goto fail;
                            }
                            ret = ngli_hmap_try_set_str(dst_hmap, entry->key.str, dup_child);
                            if (ret < 0) {
                                ngl_node_unrefp(&dup_child);
                                ngli_hmap_freep(&dst_hmap);
                                goto fail;
                            }
                        }
                        memcpy(dstp, &dst_hmap, sizeof(struct hmap *));
                    }
                    break;
                }
                case NGLI_PARAM_TYPE_STR: {
                    const char *src_str = *(const char *const *)srcp;
                    if (src_str) {
                        char *dst_str = ngli_strdup(src_str);
                        if (!dst_str)
                            goto fail;
                        memcpy(dstp, &dst_str, sizeof(char *));
                    }
                    break;
                }
                case NGLI_PARAM_TYPE_DATA: {
                    const uint8_t *src_data = *(const uint8_t *const *)srcp;
                    const size_t size = *(const size_t *)(srcp + sizeof(void *));
                    if (src_data && size) {
                        uint8_t *dst_data = ngli_try_memdup(src_data, size);
                        if (!dst_data)
                            goto fail;
                        memcpy(dstp, &dst_data, sizeof(uint8_t *));
                        memcpy(dstp + sizeof(void *), &size, sizeof(size));
                    }
                    break;
                }
                default:
                    /* Scalar types: direct memory copy */
                    memcpy(dstp, srcp, ngli_params_get_type_specs(par->type)->size);
                    break;
                }
            }
            par++;
        }
    }

    return dup;

fail:
    ngl_node_unrefp(&dup);
    return NULL;
}

struct ngl_node *ngl_node_duplicate(struct ngl_node *node, uint32_t flags)
{
    if (!node)
        return NULL;

    struct hmap *dupmap = ngli_hmap_try_create(NGLI_HMAP_TYPE_U64);
    if (!dupmap)
        return NULL;

    struct ngl_node *dup = duplicate_node(dupmap, node, flags);
    ngli_hmap_freep(&dupmap);
    return dup;
}

struct ngl_node *ngl_node_ref(struct ngl_node *node)
{
    node->refcount++;
    return node;
}

void ngl_node_unrefp(struct ngl_node **nodep)
{
    struct ngl_node *node = *nodep;

    if (!node)
        return;
    const int delete = node->refcount-- == 1;
    if (delete) {
        LOG(VERBOSE, "DELETE %s @ %p", node->label, node);
        ngli_assert(!node->ctx);
        ngli_darray_reset(&node->children);
        ngli_darray_reset(&node->parents);
        if (node->cls->free)
            node->cls->free(node);
        ngli_params_free((uint8_t *)node, ngli_base_node_params);
        ngli_params_free(node->opts, node->cls->params);
        ngli_free_aligned(node);
    }
    *nodep = NULL;
}
