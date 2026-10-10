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

"""
Generate src/unicode_data.h, the Unicode properties of the line breaking
(UAX #14) and grapheme cluster segmentation (UAX #29) algorithms, and the
emoji presentation of the code points (UTS #51), from the Unicode Character
Database files:

    gen-unicode-data.py <ucd dir> > src/unicode_data.h

The directory holds LineBreak.txt, EastAsianWidth.txt, emoji-data.txt,
GraphemeBreakProperty.txt and UnicodeData.txt of the same Unicode version.
"""

import os.path as op
import re
import sys

MAX_CODEPOINT = 0x10FFFF

# Line break classes after the LB1 resolution: AI, SG and XX resolve to AL,
# SA to CM or AL, CJ to NS
LB_CLASSES = [
    "BK", "CR", "LF", "CM", "NL", "WJ", "ZW", "GL", "SP", "ZWJ", "B2", "BA", "BB", "HY", "CB", "CL", "CP", "EX",
    "IN", "NS", "OP", "QU", "IS", "NU", "PO", "PR", "SY", "AL", "EB", "EM", "H2", "H3", "HL", "ID", "JL", "JV",
    "JT", "RI",
]

GB_PROPERTIES = [
    "Other", "CR", "LF", "Control", "Extend", "ZWJ", "Regional_Indicator", "Prepend", "SpacingMark", "L", "V",
    "T", "LV", "LVT",
]

_LINE_RE = re.compile(r"^([0-9A-F]+)(?:\.\.([0-9A-F]+))?\s*;\s*([A-Za-z0-9_]+)")
_MISSING_RE = re.compile(r"^#\s*@missing:\s*([0-9A-F]+)\.\.([0-9A-F]+)\s*;\s*([A-Za-z0-9_]+)")


def _parse(path):
    """(start, end, value) entries of a UCD property file, and its @missing defaults"""
    entries, defaults = [], []
    with open(path, encoding="utf-8") as f:
        for line in f:
            m = _MISSING_RE.match(line)
            if m:
                defaults.append((int(m.group(1), 16), int(m.group(2), 16), m.group(3)))
                continue
            line = line.split("#", 1)[0].strip()
            m = _LINE_RE.match(line)
            if m:
                start = int(m.group(1), 16)
                end = int(m.group(2), 16) if m.group(2) else start
                entries.append((start, end, m.group(3)))
    return entries, defaults


def _fill(values, entries):
    for start, end, value in entries:
        for cp in range(start, end + 1):
            values[cp] = value


def _general_categories(path) -> list[str | None]:
    """General category of every assigned code point, None for the unassigned ones"""
    categories: list[str | None] = [None] * (MAX_CODEPOINT + 1)
    first = 0
    with open(path, encoding="utf-8") as f:
        for line in f:
            fields = line.split(";")
            cp, name, category = int(fields[0], 16), fields[1], fields[2]
            if name.endswith(", First>"):
                first = cp
            elif name.endswith(", Last>"):
                for c in range(first, cp + 1):
                    categories[c] = category
            else:
                categories[cp] = category
    return categories


def _ranges(values, keep=lambda v: True):
    """Ranges (start, end, value) of the consecutive code points sharing a value"""
    ranges = []
    start = 0
    for cp in range(1, MAX_CODEPOINT + 2):
        if cp > MAX_CODEPOINT or values[cp] != values[start]:
            if keep(values[start]):
                ranges.append((start, cp - 1, values[start]))
            start = cp
    return ranges


def _line_break_classes(ucd, categories):
    entries, defaults = _parse(op.join(ucd, "LineBreak.txt"))
    values = ["XX"] * (MAX_CODEPOINT + 1)
    _fill(values, defaults)
    _fill(values, entries)
    for cp, value in enumerate(values):
        if value in ("AI", "SG", "XX"):
            values[cp] = "AL"
        elif value == "SA":
            values[cp] = "CM" if categories[cp] in ("Mn", "Mc") else "AL"
        elif value == "CJ":
            values[cp] = "NS"
    return values


def _binary_property(path, name):
    entries, _ = _parse(path)
    values = [False] * (MAX_CODEPOINT + 1)
    _fill(values, [(start, end, True) for start, end, value in entries if value == name])
    return values


def _emit_ranges(name, ranges, value_name=None):
    print(f"static const struct unicode_range {name}[] = {{")
    for start, end, value in ranges:
        v = f"UNICODE_{value_name}_{value.upper()}" if value_name else "1"
        print(f"    {{0x{start:06X}, 0x{end:06X}, {v}}},")
    print("};")
    print()


def main():
    ucd = sys.argv[1]
    with open(op.join(ucd, "LineBreak.txt"), encoding="utf-8") as f:
        m = re.match(r"# LineBreak-([0-9.]+)\.txt", f.readline())
    if not m:
        raise SystemExit("LineBreak.txt has no version header")
    version = m.group(1)

    categories = _general_categories(op.join(ucd, "UnicodeData.txt"))
    lb = _line_break_classes(ucd, categories)

    gb_entries, _ = _parse(op.join(ucd, "GraphemeBreakProperty.txt"))
    gb = ["Other"] * (MAX_CODEPOINT + 1)
    _fill(gb, gb_entries)

    ext_pict = _binary_property(op.join(ucd, "emoji-data.txt"), "Extended_Pictographic")
    emoji_presentation = _binary_property(op.join(ucd, "emoji-data.txt"), "Emoji_Presentation")

    eaw_entries, eaw_defaults = _parse(op.join(ucd, "EastAsianWidth.txt"))
    eaw = ["N"] * (MAX_CODEPOINT + 1)
    _fill(eaw, eaw_defaults)
    _fill(eaw, eaw_entries)

    # LB30: opening and closing punctuation which is East Asian (wide)
    lb30_wide = [lb[cp] in ("OP", "CP") and eaw[cp] in ("F", "W", "H") for cp in range(MAX_CODEPOINT + 1)]
    # LB30b: unassigned extended pictographic code points, reserved for emojis
    lb30b_pict = [ext_pict[cp] and categories[cp] is None for cp in range(MAX_CODEPOINT + 1)]

    print(f"/* Generated by scripts/gen-unicode-data.py from the Unicode {version} Character Database, do not edit */")
    print()
    print("#ifndef UNICODE_DATA_H")
    print("#define UNICODE_DATA_H")
    print()
    print("#include <stdint.h>")
    print()
    print(f'#define UNICODE_DATA_VERSION "{version}"')
    print()
    print("/* Line break classes, resolved as UAX #14 LB1 specifies */")
    print("enum unicode_lb {")
    for c in LB_CLASSES:
        print(f"    UNICODE_LB_{c},")
    print("};")
    print()
    print("enum unicode_gb {")
    for p in GB_PROPERTIES:
        print(f"    UNICODE_GB_{p.upper()},")
    print("};")
    print()
    print("struct unicode_range {")
    print("    uint32_t start;")
    print("    uint32_t end;")
    print("    uint8_t value;")
    print("};")
    print()
    print("/* The code points outside the ranges are AL */")
    _emit_ranges("unicode_lb_ranges", _ranges(lb, lambda v: v != "AL"), "LB")
    print("/* The code points outside the ranges are Other */")
    _emit_ranges("unicode_gb_ranges", _ranges(gb, lambda v: v != "Other"), "GB")
    _emit_ranges("unicode_extended_pictographic_ranges", _ranges(ext_pict, lambda v: v))
    _emit_ranges("unicode_emoji_presentation_ranges", _ranges(emoji_presentation, lambda v: v))
    _emit_ranges("unicode_lb30_east_asian_ranges", _ranges(lb30_wide, lambda v: v))
    _emit_ranges("unicode_lb30b_pictographic_ranges", _ranges(lb30b_pict, lambda v: v))
    print("#endif")


if __name__ == "__main__":
    main()
