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

"""Bundle libnopeutil in a library's Meson source distribution."""

import io
import os
import subprocess
import tarfile
from pathlib import Path

dst = Path(os.environ["MESON_PROJECT_DIST_ROOT"]) / "libnopeutil"
if not dst.exists():
    src = Path(__file__).resolve().parent.parent
    # Match Meson's archive of HEAD, excluding local edits and untracked files.
    archive = subprocess.check_output(["git", "archive", "--format=tar", "HEAD"], cwd=src)
    with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
        # Extraction filters need Python 3.12 (or a security backport)
        if hasattr(tarfile, "data_filter"):
            tar.extractall(dst, filter="data")
        else:
            tar.extractall(dst)
