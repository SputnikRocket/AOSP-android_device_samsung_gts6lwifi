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
# Runs ninja as Android's build system would, for some targets of the ninja
# files that analyze.sh left. Runs in the host container, at the top of the
# source tree, without a network.

set -eo pipefail

mapfile -t -d '' env <out/ci/env
mkdir -p out/soong/.temp
ccache -d /ccache -M 20G >/dev/null

# A line now and then instead of one for each of some 100,000 steps
(
	start=$(wc -l <out/.ninja_log)
	while sleep 300; do
		echo "$(date +%T) $(($(wc -l <out/.ninja_log) - start)) files made," \
			"load $(cut -d' ' -f1 /proc/loadavg)," \
			"$(free -m | awk 'NR == 2 {m = $7} NR == 3 {s = $3} END {print m " MB free, " s " MB swapped out"}')," \
			"$(df -BG --output=avail out | tail -n1 | tr -d ' ') of disk left"
	done
) &

status=0
# -k 0: one run shows all errors
env -i "${env[@]}" prebuilts/build-tools/linux-x86/bin/ninja -f out/ci/build.ninja \
	-o usesphonyoutputs=yes -d keepdepfile -d keeprsp -d stats \
	-w dupbuild=err -w missingdepfile=err --quiet -k 0 "$@" || status=$?
ccache -d /ccache -s
exit "$status"
