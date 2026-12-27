#!/usr/bin/env python3
#
# Copyright (C) 2026 The Android Open Source Project
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#      http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
"""Merges the ninja logs of a build that was split between runners.

Ninja rebuilds a file unless .ninja_log has the command that made it and, for
compilers that report the headers they read, .ninja_deps has those. The files
of every runner get the same time (see store.sh), and so do their records here,
so ninja takes them all as up to date with each other.

Reads the layout of Android's ninja: .ninja_log version 5 and .ninja_deps
version 4. Another version is an error rather than a build from scratch.
"""

import argparse
import array
import pathlib
import struct
import sys

LOG_HEADER = b"# ninja log v5\n"
DEPS_HEADER = b"# ninjadeps\n" + struct.pack("<i", 4)


def merge_logs(files, mtime):
    """The merged log, later files' records taking the place of earlier ones'."""
    records = {}
    for path in files:
        with open(path, "rb") as log:
            header = log.readline()
            if header and header != LOG_HEADER:
                raise SystemExit(f"{path}: unknown version {header!r}")
            for line in log:
                fields = line.split(b"\t")
                # An interrupted ninja may leave half a line at the end
                if len(fields) == 5 and line.endswith(b"\n"):
                    start, end, _, output, command = fields
                    records[output] = b"\t".join((start, end, mtime, output, command))
    return LOG_HEADER + b"".join(records.values())


def merge_deps(files, mtime):
    """The merged headers' log: paths are numbered in each file on its own."""
    numbers = {}
    records = {}
    for path in files:
        data = memoryview(pathlib.Path(path).read_bytes())
        if not data:
            continue
        if data[:len(DEPS_HEADER)] != DEPS_HEADER:
            raise SystemExit(f"{path}: unknown version")
        # This file's numbers to the merged file's
        local = []
        offset = len(DEPS_HEADER)
        while offset + 4 <= len(data):
            (size,) = struct.unpack_from("<I", data, offset)
            offset += 4
            is_deps, size = size >> 31, size & 0x7fffffff
            if offset + size > len(data):
                break
            if is_deps:
                ids = array.array("i", data[offset:offset + size].tobytes())
                # The output, its time (two words), and the headers
                records[local[ids[0]]] = array.array("i", [local[i] for i in ids[3:]])
            else:
                name = bytes(data[offset:offset + size - 4]).rstrip(b"\0")
                local.append(numbers.setdefault(name, len(numbers)))
            offset += size

    out = [DEPS_HEADER]
    for number, name in enumerate(numbers):
        padded = name + b"\0" * (-len(name) % 4)
        out.append(struct.pack("<I", len(padded) + 4) + padded
                   + struct.pack("<I", ~number & 0xffffffff))
    for output, headers in records.items():
        out.append(struct.pack("<IiQ", (12 + 4 * len(headers)) | 1 << 31, output, mtime))
        out.append(headers.tobytes())
    return b"".join(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mtime", type=int, required=True, help="the files' time, in seconds")
    parser.add_argument("--out", required=True, help="the directory for the merged logs")
    parser.add_argument("dirs", nargs="+", help="directories with logs, the oldest first")
    args = parser.parse_args()
    assert sys.byteorder == "little"

    nanoseconds = args.mtime * 10 ** 9
    out = pathlib.Path(args.out)
    for name, merged in ((".ninja_log", lambda f: merge_logs(f, b"%d" % nanoseconds)),
                         (".ninja_deps", lambda f: merge_deps(f, nanoseconds))):
        files = [p for p in (pathlib.Path(d) / name for d in args.dirs) if p.exists()]
        if files:
            data = merged(files)
            (out / name).write_bytes(data)
            print(f"{name}: {len(files)} files, {len(data) / 1e6:.1f} MB")


if __name__ == "__main__":
    main()
