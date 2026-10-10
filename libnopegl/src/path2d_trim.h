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

#ifndef PATH2D_TRIM_H
#define PATH2D_TRIM_H

#include "path2d.h"

enum path2d_trim_mode {
    NGLI_PATH2D_TRIM_MODE_PATH,    /* fractions of the length of the whole path, its contours one after the other */
    NGLI_PATH2D_TRIM_MODE_CONTOUR, /* fractions of the length of each contour */
};

/* Length of a path: of its contours, the closing lines included */
double ngli_path2d_get_length(const struct path2d *s);

/*
 * Keep the part of src from start to end, fractions of its length clamped to
 * [0, 1] and moved by offset: the part wraps around the end of the length.
 * The curves are cut exactly, the closed contours kept whole stay closed.
 */
int ngli_path2d_trim(struct path2d *dst, const struct path2d *src, float start, float end, float offset,
                     enum path2d_trim_mode mode);

#endif
