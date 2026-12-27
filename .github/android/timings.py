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
"""Prints how many seconds each file of a build took, from its .ninja_log.

plan_build.py balances the next build's shards with it.
"""

import json
import sys

# What takes less doesn't matter to the plan
SHORTEST = 0.1


def main():
    seconds = {}
    with open(sys.argv[1], encoding="utf-8") as log:
        next(log)
        for line in log:
            start, end, _, output, _ = line.rstrip("\n").split("\t")
            seconds[output] = (int(end) - int(start)) / 1000
    json.dump({o: round(s, 1) for o, s in sorted(seconds.items()) if s >= SHORTEST}, sys.stdout)


if __name__ == "__main__":
    main()
