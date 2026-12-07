#!/usr/bin/env python3
#
# Copyright 2026 Matthieu Bouron <matthieu.bouron@gmail.com>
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

"""Generate private C names and clangd's reverse mapping from the same list."""

import sys
from pathlib import Path

# Each library compiles its own copy of these functions.
FUNCTIONS = [
    "asprintf",
    "bstr_check",
    "bstr_clear",
    "bstr_create",
    "bstr_freep",
    "bstr_len",
    "bstr_print",
    "bstr_printf",
    "bstr_strdup",
    "bstr_strptr",
    "bstr_truncate",
    "bstr_write",
    "calloc",
    "crc32",
    "crc32_mem",
    "darray_free_",
    "darray_grow_",
    "darray_reserve_",
    "darray_try_grow_",
    "darray_try_reserve_",
    "free",
    "free_aligned",
    "gettime_relative",
    "hmap_count",
    "hmap_create",
    "hmap_create_ptr",
    "hmap_freep",
    "hmap_get_ptr",
    "hmap_get_str",
    "hmap_get_u64",
    "hmap_next",
    "hmap_set_free_func",
    "hmap_set_ptr",
    "hmap_set_str",
    "hmap_set_u64",
    "hmap_try_create",
    "hmap_try_create_ptr",
    "hmap_try_set_ptr",
    "hmap_try_set_str",
    "hmap_try_set_u64",
    "malloc",
    "malloc_aligned",
    "numbered_lines",
    "oom",
    "rc_ref",
    "rc_unrefp",
    "realloc",
    "sleep_ms",
    "str_is_empty",
    "strdup",
    "thread_set_name",
    "try_calloc",
    "try_malloc",
    "try_malloc_aligned",
    "try_memdup",
    "try_realloc",
]

# Header-only helpers retain a single definition under their shared names.
HEADER_NAMES = [
    "ALIGN",
    "ALIGNED_MAT",
    "ALIGNED_VEC",
    "ALIGNMENT",
    "ALIGN_MASK",
    "ALIGN_VAL",
    "ARG_F",
    "ARG_MAT2",
    "ARG_MAT3",
    "ARG_MAT4",
    "ARG_VEC2",
    "ARG_VEC3",
    "ARG_VEC4",
    "ARRAY_MEMDUP",
    "ARRAY_SIZE",
    "ATTR_ALIGNED",
    "CLAMP",
    "CRC32_INIT",
    "DARRAY",
    "DECLARE_DARRAY_WITH_NAME",
    "DEFINE_DARRAY_FIND",
    "FIELD_SIZEOF",
    "FMT_F",
    "FMT_MAT2",
    "FMT_MAT3",
    "FMT_MAT4",
    "FMT_VEC2",
    "FMT_VEC3",
    "FMT_VEC4",
    "HAS_ALL_FLAGS",
    "HMAP_TYPE_NB",
    "HMAP_TYPE_PTR",
    "HMAP_TYPE_STR",
    "HMAP_TYPE_U64",
    "IS_ALIGNED",
    "IS_POW2",
    "MAX",
    "MIN",
    "NS_PER_SEC",
    "RC_CHECK_STRUCT",
    "RC_CREATE",
    "RC_REF",
    "RC_UNREFP",
    "STATIC_ASSERT",
    "SWAP",
    "US_PER_SEC",
    "assert",
    "clz",
    "darray_clear",
    "darray_data_alias",
    "darray_foreach",
    "darray_get",
    "darray_insert",
    "darray_is_empty",
    "darray_move",
    "darray_pop",
    "darray_pop_unsafe",
    "darray_push",
    "darray_remove",
    "darray_remove_if",
    "darray_remove_range",
    "darray_reserve",
    "darray_reset",
    "darray_set_free_func",
    "darray_tail",
    "darray_try_push",
    "darray_try_reserve",
    "freep",
    "freep_aligned",
    "freep_func",
    "log2",
    "may_alias",
    "printf_format",
    "rc",
    "unused",
    "user_free_func_type",
]


def names(prefix, name):
    if name.isupper():
        return f"{prefix.upper()}_{name}", f"NPRIV_{name}"
    return f"{prefix}_{name}", f"npriv_{name}"


def generate(prefix, output):
    functions = [names(prefix, name) for name in FUNCTIONS]
    if output.suffix == ".cfg":
        # Command-line aliases let clangd jump from native calls to the shared C definitions.
        lines = ["-DNPRIV_SOURCE_NAMES"]
        lines.extend(f"-D{local}={shared}" for local, shared in functions)
    else:
        lines = ["#ifndef NPRIV_PREFIX_H", "#define NPRIV_PREFIX_H", "", "#ifndef NPRIV_SOURCE_NAMES"]
        lines.extend(f"#define {shared} {local}" for local, shared in functions)
        lines.extend(["#endif", ""])
        for name in HEADER_NAMES:
            local, shared = names(prefix, name)
            lines.append(f"#define {local} {shared}")
        lines.extend(["", "#endif"])
    output.write_text("\n".join(lines) + "\n", encoding="utf-8")


if __name__ == "__main__":
    prefix, output = sys.argv[1:]
    generate(prefix, Path(output))
