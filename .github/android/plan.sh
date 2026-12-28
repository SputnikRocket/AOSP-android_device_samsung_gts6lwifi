#!/bin/bash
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
#
# Plans who builds what, from the ninja files that analyze.sh left. Runs in the
# host container, at the top of the source tree, of which it needs only out.
# Leaves out/ci:
#
#   trim         the build's ninja files, with only the steps that the goals need
#   build.ninja  those, and a target for each shard (ci-<shard>); ci-all is for the packaging
#   plan.json    the shards

set -eo pipefail

read -ra goals <<<"$GOALS"
# The build's own ninja file, the one place that names all others
combined=(out/combined*.ninja)
[ ${#combined[@]} -eq 1 ] || { echo "Which one of ${combined[*]}?" >&2; exit 1; }
ulimit -s unlimited
python3 -I /ci/trim_ninja.py --out out/ci/trim "${combined[0]}" "${goals[@]}"
out/ci/ninja/bin/ninja -f out/ci/trim/0.ninja -t graph ci-all >/tmp/graph
ls -lh /tmp/graph
python3 -I /ci/plan_build.py --shards "$SHARDS" --timings "$TIMINGS" --private "$PRIVATE" \
	--include out/ci/trim/0.ninja --ninja-file out/ci/build.ninja --plan out/ci/plan.json </tmp/graph
