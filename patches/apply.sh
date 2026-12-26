#!/bin/sh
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
# Applies this directory's patches to the AOSP projects they are named after
# (packages/modules/Connectivity/*.patch to packages/modules/Connectivity).
# Run it from the top of the AOSP tree, after each repo sync:
#
#   device/samsung/gts6lwifi/patches/apply.sh
#
# Patches that are there already are left alone, so it can run again.
# libcamera's (external/libcamera-upstream) are camera/libcamera/setup.sh's.

set -e

patches=$(dirname "$(readlink -f "$0")")
top=$(pwd)

if [ ! -f "$top/build/envsetup.sh" ]; then
	echo "$0: run this from the top of the AOSP tree" >&2
	exit 1
fi

(cd "$patches" && find . -path ./external/libcamera-upstream -prune -o \
	-name '*.patch' -print | sort) | while read -r patch; do
	patch=${patch#./}
	project=$(dirname "$patch")
	if git -C "$top/$project" apply --reverse --check "$patches/$patch" 2>/dev/null; then
		echo "$patch: already applied"
	elif git -C "$top/$project" apply "$patches/$patch"; then
		echo "$patch: applied"
	else
		echo "$0: $patch doesn't apply" >&2
		exit 1
	fi
done
