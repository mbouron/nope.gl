/*
 * Copyright 2026 Matthieu Bouron <matthieu.bouron@gmail.com>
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

#ifndef NODE_PATH2D_H
#define NODE_PATH2D_H

#include <stdint.h>

#include "path2d.h"

struct ngl_node;

/*
 * First member of the private data of the path geometry nodes: the path as of
 * the last update, and a version bumped every time it changes.
 */
struct path2d_info {
    struct path2d path;
    uint64_t version;
};

extern const uint32_t ngli_path2d_node_types[];

/* The path of a TextPath2D at time t, without context */
int ngli_textpath2d_build_at(struct ngl_node *node, double t, struct path2d *dst);

#endif
