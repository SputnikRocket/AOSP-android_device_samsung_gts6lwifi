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
# Has Android's build system write its ninja files, without building anything,
# then plans who builds what. Runs in the host container, at the top of the
# source tree. Leaves out/ci:
#
#   env          the environment the build system gives ninja
#   build.ninja  its ninja files, and a target for each shard (ci-<shard>)
#   plan.json    the shards

set -eo pipefail

export USE_CCACHE=1 CCACHE_EXEC=/usr/bin/ccache CCACHE_DIR=/ccache
# Instead of hashing the compiler for each file: its commit
export CCACHE_COMPILERCHECK="string:$CLANG"
export BUILD_USERNAME=build-user BUILD_HOSTNAME=build-host HOME=/root
# siso, the default, keeps no state that could be merged between runners
export SOONG_NINJA=ninja

mkdir -p out/ci
read -ra goals <<<"$GOALS"

# In place of the build: a ninja file that has the goals write down what
# environment they run in
{
	printf 'builddir = out/ci\nrule env\n  command = env -0 >out/ci/env\nbuild ci-env: env\n'
	printf 'build %s: phony ci-env\n' "${goals[@]}"
} >out/ci/env.ninja

# Soong needs over 50 GB at Go's default, which lets its heap double before it
# collects garbage. It runs without any environment but what soong_ui sets, so
# soong_ui has to pass on another limit. This copy of it only does the analysis.
soong_ui=build/soong/ui/build/soong.go
sed -i 's/^\tinvocationEnv := make(map\[string\]string)$/&\n\tinvocationEnv["GOGC"] = "50"/' "$soong_ui"
grep -q '"GOGC"' "$soong_ui" || { echo "Nowhere to set GOGC in $soong_ui" >&2; exit 1; }

source build/envsetup.sh
lunch "$LUNCH"
(while sleep 120; do free -m | awk 'NR > 1 {printf "%s %d of %d MB  ", $1, $3, $2} END {print ""}'; df -h --output=avail . | tail -n1; done) &
monitor=$!
NINJA_ARGS="-f out/ci/env.ninja" m "${goals[@]}"
kill "$monitor"
[ -s out/ci/env ]

# The build's own ninja file, the one place that names all others
combined=(out/combined*.ninja)
[ ${#combined[@]} -eq 1 ] || { echo "Which one of ${combined[*]}?" >&2; exit 1; }
ulimit -s unlimited
prebuilts/build-tools/linux-x86/bin/ninja -f "${combined[0]}" -t graph "${goals[@]}" >/tmp/graph
ls -lh /tmp/graph
python3 -I /ci/plan_build.py --shards "$SHARDS" --timings "$TIMINGS" --private "$PRIVATE" \
	--include "${combined[0]}" --ninja-file out/ci/build.ninja --plan out/ci/plan.json </tmp/graph
