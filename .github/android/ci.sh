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
# The steps of the Android build's workflows (see README.md here). Each result
# is one file, uploaded as an artifact of that name. The name has a hash of what
# the result was made from, so a job first looks for its result, from any
# earlier run, and only works if there is none.

set -euo pipefail

here=$(dirname "$(readlink -f "$0")")
repo_root=$(readlink -f "$here/../..")

# Raise it to make every result anew, when a change here makes the old ones wrong
readonly FORMAT=1

# Ninja compares times, which differ between runners. All source files get one,
# all results of the build a later one.
readonly SOURCE_TIME=1230768000
readonly OUT_TIME=1230768060

# Paths are part of the results: they are the same on every runner
readonly TOP=/aosp
readonly WORK=/mnt/android-ci
readonly CCACHE=/ccache

readonly AOSP_DEFAULT=android-17.0.0_r2
readonly MANIFEST_URL=https://android.googlesource.com/platform/manifest
readonly DEVICE=device/samsung/gts6lwifi
readonly KERNEL_REPOSITORY=SputnikRocket/linux-android-gts6lwifi
readonly KERNEL_WORKFLOW=build-kernel.yml
readonly BLOBS=vendor/samsung/gts6lwifi

note() { echo "::notice title=$1::$2"; }
warn() { echo "::warning title=$1::$2"; }
die() { echo "::error title=$1::$2"; exit 1; }
output() { echo "$1=$2" | tee -a "$GITHUB_OUTPUT"; }
summary() { cat >>"$GITHUB_STEP_SUMMARY"; }
setting() { jq -r ".$1" "$WORK/setup/setup.json"; }

# retry <times> <command>...
retry() {
	local n=$1 i
	shift
	for ((i = 1; ; i++)); do
		"$@" && return
		[ "$i" -lt "$n" ] || return 1
		sleep $((10 * i))
	done
}

# ---- Artifacts ----

# Pull requests from forks can upload artifacts here, too: only take those of
# runs of this repository's own code
readonly OWN='(.expired | not) and
	.workflow_run.head_repository_id == .workflow_run.repository_id'

# The newest artifact of a name, as JSON
find_artifact() {
	retry 4 gh api "repos/$GITHUB_REPOSITORY/actions/artifacts?name=$1&per_page=100" --jq \
		"[.artifacts[] | select($OWN)] | max_by(.created_at) // empty | {id, name, digest}"
}

have() {
	local found
	found=$(find_artifact "$1") || die "GitHub" "can't list the artifacts"
	[ -n "$found" ]
}

# download <repository> <artifact ID> <file>: goes on where a transfer was cut off
download() {
	local url try slowest
	for try in 1 2 3 4 5 6 7 8; do
		# The address is only good for a minute, but then for the whole transfer
		url=$(curl -sS -o /dev/null -w '%{redirect_url}' -H "Authorization: Bearer $GH_TOKEN" \
			"$GITHUB_API_URL/repos/$1/actions/artifacts/$2/zip") || url=
		# Another transfer is mostly faster than waiting for a slow one
		slowest=$((try < 5 ? 10000000 : 100000))
		if [ -n "$url" ] && curl -fsS --speed-limit "$slowest" --speed-time 20 -C - -o "$3" "$url"; then
			return
		fi
		echo "$3: transfer cut off, trying again" >&2
		sleep $((5 * try))
	done
	return 1
}

# fetch <name> <directory>
fetch() {
	local name=$1 file=$2/$1 info digest
	info=$(find_artifact "$name")
	[ -n "$info" ] || die "Missing result" "$name is gone or was never made: run the workflow before this one"
	download "$GITHUB_REPOSITORY" "$(jq -r .id <<<"$info")" "$file"
	digest=$(jq -r '.digest // empty' <<<"$info")
	if [ -n "$digest" ] && [ "$digest" != "sha256:$(sha256sum "$file" | cut -d' ' -f1)" ]; then
		die "Damaged result" "$name isn't what was uploaded"
	fi
	echo "$name: $(du -h "$file" | cut -f1)"
}

# fetch_all <directory> <name>...: four at a time
fetch_all() {
	local dir=$1 name pid pids=()
	shift
	for name; do
		while [ "$(jobs -rp | wc -l)" -ge 4 ]; do sleep 1; done
		fetch "$name" "$dir" &
		pids+=($!)
	done
	for pid in "${pids[@]}"; do
		wait "$pid" || die "Download failed" "see the log"
	done
}

# ---- The runner ----

# What is enough for the small jobs
init() {
	sudo mkdir -p "$TOP" "$WORK" "$CCACHE"
	sudo chown "$USER" "$TOP" "$WORK" "$CCACHE"
	mkdir -p "$WORK"/{setup,layers,mnt,result}
}

prepare() {
	init
	# Room for the sources and the build: a hosted runner has 145 GB, almost
	# half of it full of tools that Android doesn't use
	df -h / | tail -n1
	docker image prune --all --force >/dev/null
	sudo rm -rf /usr/local/lib/android /usr/share/dotnet /opt/ghc /usr/local/.ghcup \
		/opt/hostedtoolcache /usr/share/swift /opt/microsoft /opt/google /opt/az \
		/usr/local/share/boost /usr/local/share/powershell /usr/local/share/chromium \
		/usr/local/julia* /usr/lib/jvm >/dev/null 2>&1 &
	# That takes minutes, and only the analysis needs the room at once
	[ "${SWAP_GB:-12}" -le 12 ] || wait

	if ! command -v mksquashfs >/dev/null; then
		sudo apt-get update -qq
		sudo apt-get install -yqq squashfs-tools >/dev/null
	fi

	# Soong's analysis needs several times the runner's memory. What is swapped
	# out is compressed first, and part of it stays in memory.
	sudo fallocate -l "${SWAP_GB:-12}G" "$WORK/swap"
	sudo chmod 600 "$WORK/swap"
	sudo mkswap "$WORK/swap" >/dev/null
	sudo swapon "$WORK/swap"
	local setting
	for setting in compressor=zstd max_pool_percent=40 "enabled=${X_ZSWAP:-Y}"; do
		echo "${setting#*=}" | sudo tee "/sys/module/zswap/parameters/${setting%%=*}" >/dev/null ||
			echo "zswap: no $setting"
	done
	df -h / | tail -n1
	free -g
}

load_host() {
	fetch "$1" "$WORK"
	zstd -dcq "$WORK/$1" | docker load
	# TEMPORARY: to go on with a build that was started without it
	docker build -q -t android-host - <<-'EOF'
		FROM android-host
		RUN apt-get update -qq --snapshot 20261215T000000Z && \
			apt-get install -yqq --no-install-recommends --snapshot 20261215T000000Z pkg-config
	EOF
}

# in_host <docker options>... -- <command>...: runs in the build's host container
in_host() {
	local options=()
	while [ "$1" != -- ]; do options+=("$1"); shift; done
	shift
	docker run --rm --init --privileged --hostname build-host \
		-v "$TOP:$TOP" -v "$WORK:$WORK" -v "$CCACHE:$CCACHE" -v "$here:/ci:ro" \
		-w "$TOP" "${options[@]}" android-host "$@"
}

# ---- Layers ----
#
# The sources and each runner's results are compressed file system images. They
# are mounted on top of each other, which takes no time, and no room for
# unpacked copies. What is written goes to a directory of its own, $upper: the
# next layer.

upper=

# mount_tree <layer>...: at $TOP, the lowest layer first
mount_tree() {
	local lower="" name n=0
	for name; do
		n=$((n + 1))
		mkdir -p "$WORK/mnt/$name"
		mountpoint -q "$WORK/mnt/$name" ||
			sudo mount -o loop,ro "$WORK/layers/$name" "$WORK/mnt/$name"
		# Short names: all of them have to fit into a page
		ln -sfn "$WORK/mnt/$name" "$WORK/$n"
		lower=$WORK/$n${lower:+:$lower}
	done
	upper=$(mktemp -d "$WORK/upper.XXXXXX")
	mkdir "$upper.work"
	chmod 755 "$upper"
	sudo mount -t overlay android -o \
		"lowerdir=$lower,upperdir=$upper,workdir=$upper.work,redirect_dir=off,metacopy=off,index=off" "$TOP"
}

# pack <directory> <file> <time> [<option>...]: a layer, the same for the same files
pack() {
	local dir=$1 file=$2 time=$3
	shift 3
	# Without the extended attributes, with which overlayfs would hide the
	# directories that other runners' layers have in common with this one
	sudo mksquashfs "$dir" "$file" -comp zstd -Xcompression-level 6 -no-xattrs -all-root \
		-all-time "$time" -mkfs-time "$time" -no-progress -quiet "$@"
	sudo chown "$USER" "$file"
	ls -lh "$file"
}

# merge_ninja_state <layer>...: the records of all layers' builds, for ninja
merge_ninja_state() {
	local dirs=() name
	for name; do
		[ ! -d "$WORK/mnt/$name/out" ] || dirs+=("$WORK/mnt/$name/out")
	done
	sudo python3 -I "$here/ninja_state.py" --mtime "$OUT_TIME" --out "$TOP/out" "${dirs[@]}"
}

# ---- The build's setup ----

load_setup() {
	local name=${1:-}
	if [ -z "$name" ]; then
		# Started by hand, for the newest one
		name=$(gh api "repos/$GITHUB_REPOSITORY/actions/artifacts?per_page=100" --jq \
			"[.artifacts[] | select((.name | startswith(\"setup-\")) and $OWN)]
			 | max_by(.created_at) // empty | .name")
		[ -n "$name" ] || die "No setup" "run the setup workflow first"
	fi
	fetch "$name" "$WORK"
	tar -xf "$WORK/$name" -C "$WORK/setup"
	note "Build" "$name: $(setting lunch) of $(setting aosp)"
	output setup "$name"
}

source_layer() { echo "source-$(jq -r ".[] | select(.index == $1) | .key" "$WORK/setup/parts.json").squashfs"; }
source_layers() { jq -r '.[] | "source-\(.key).squashfs"' "$WORK/setup/parts.json"; }
tree_layer() { echo "tree-$(setting id).squashfs"; }
analysis_layer() { echo "analysis-$(setting id).squashfs"; }
# The build, and how it is split
plan_id() {
	echo "$(setting id)-$(cat "$here"/{plan.sh,plan_build.py,trim_ninja.py} | sha256sum | cut -c1-8)"
}
plan_file() { echo "plan-$(plan_id).json"; }
shard_layer() { echo "$1-$(plan_id).squashfs"; }

# The host image, built once and then the same file for every runner
host() {
	local key name
	key=$({ echo "$FORMAT"; cat "$here/Dockerfile"; } | sha256sum | cut -c1-16)
	name=android-host-$key.tar.zst
	output host "$name"
	if have "$name"; then
		load_host "$name"
		return
	fi
	docker build -t android-host "$here"
	docker save android-host | zstd -T0 -10 -q -o "$WORK/result/$name"
	output upload "$WORK/result/$name"
}

# fetch_kernel <run> <directory>: the image and the modules, both of one run
fetch_kernel() {
	local run=$1 dir=$2 from=$WORK/kernel list name id
	list=$(gh api "repos/$KERNEL_REPOSITORY/actions/runs/$run/artifacts" --jq \
		'.artifacts[] | select(.expired | not) | "\(.id) \(.name)"')
	mkdir -p "$dir/modules" "$from/root"
	for name in kernel modules; do
		id=$(sed -nE "s/^([0-9]+) gts6lwifi-mainline-$name-[0-9]+$/\1/p" <<<"$list")
		[ -n "$id" ] || die "No kernel" "run $run of $KERNEL_REPOSITORY has no $name any more"
		download "$KERNEL_REPOSITORY" "$id" "$from/$name.zip"
		unzip -qo "$from/$name.zip" -d "$from/$name"
	done
	cp "$from"/kernel/{Image-dtb,dtbo.img,kernelrelease.txt} "$dir/"
	tar -xzf "$from"/modules/modules-*.tar.gz -C "$from/root"
	# Those that BoardConfig.mk lists
	for name in $(sed -n '/^GTS6LWIFI_KERNEL_MODULES :=/,/[^\\]$/p' "$repo_root/BoardConfig.mk" |
		grep -oE '[A-Za-z0-9_-]+\.ko'); do
		find "$from/root" -name "$name" -exec cp {} "$dir/modules/" \;
		[ -f "$dir/modules/$name" ] || die "No kernel" "run $run has no $name"
	done
}

setup() {
	local host=$1 s=$WORK/setup aosp=${AOSP:-$AOSP_DEFAULT} lunch=${LUNCH:-} run=${KERNEL_RUN:-52138882933}
	local branch device_commit firmware="" id

	[[ $aosp =~ ^[A-Za-z0-9._/-]+$ ]] || die "AOSP" "'$aosp' isn't a branch or a tag"
	# The first of the device's own choices, unless told otherwise
	[ -n "$lunch" ] || lunch=$(grep -oEm1 'gts6lwifi-[a-z0-9_]+-(userdebug|user|eng)' "$repo_root/AndroidProducts.mk")
	# The last change to the device that isn't one to its workflows
	device_commit=$(git -C "$repo_root" log -1 --format=%H -- . ':!.github')

	if [ -z "$run" ]; then
		branch=$(gh api "repos/$KERNEL_REPOSITORY" --jq .default_branch)
		run=$(gh api -X GET "repos/$KERNEL_REPOSITORY/actions/workflows/$KERNEL_WORKFLOW/runs" \
			-f status=success -f branch="$branch" -F per_page=1 --jq '.workflow_runs[0].id // empty')
		[ -n "$run" ] || die "No kernel" "no run for $branch of $KERNEL_REPOSITORY has passed"
	fi
	fetch_kernel "$run" "$s/kernel"

	if [ -n "${FIRMWARE_REPOSITORY:-}" ]; then
		[ -n "${IMAGE_PASSPHRASE:-}" ] || die "Firmware" \
			"set the secret IMAGE_PASSPHRASE, too: images with Samsung's firmware are only uploaded encrypted"
		firmware=$(git ls-remote "https://x-access-token:$FIRMWARE_TOKEN@github.com/$FIRMWARE_REPOSITORY" HEAD | cut -f1)
		[ -n "$firmware" ] || die "Firmware" "can't read $FIRMWARE_REPOSITORY with FIRMWARE_TOKEN"
	else
		warn "No Samsung firmware" "the images will have no Wi-Fi, Bluetooth, modem, sensors or speaker protection (see .github/android/README.md)"
	fi
	[ -z "${ADB_KEYS:-}" ] || printf '%s\n' "$ADB_KEYS" >"$s/adb_keys"

	mkdir -p "$WORK/repo/.repo/local_manifests" "$WORK/sizes"
	cp "$repo_root"/local_manifests/*.xml "$repo_root/camera/libcamera/local_manifest.xml" \
		"$WORK/repo/.repo/local_manifests/"
	in_host -w "$WORK/repo" -e "AOSP=$aosp" -e "MANIFEST_URL=$MANIFEST_URL" -- sh -ec '
		repo init -q --depth=1 -u "$MANIFEST_URL" -b "$AOSP" \
			--repo-url=file:///opt/repo --repo-rev=stable --no-repo-verify
		repo manifest -o merged.xml
		repo list -a -p >paths.txt'
	! have project-sizes.json || fetch project-sizes.json "$WORK/sizes"
	python3 -I "$here/pin_manifest.py" --manifest "$WORK/repo/merged.xml" \
		--manifest-url "$MANIFEST_URL" --paths "$WORK/repo/paths.txt" \
		--revision "$DEVICE=$device_commit" --sizes "$WORK/sizes/project-sizes.json" \
		--parts "${SOURCE_PARTS:-6}" --salt "$FORMAT" --workdir "$WORK/superproject.git" --out "$s"

	jq -n --arg aosp "$aosp" --arg lunch "$lunch" --arg goals "${GOALS:-droid}" \
		--argjson shards "${SHARDS:-12}" --arg device "$device_commit" --arg kernel_run "$run" \
		--arg firmware "$firmware" --arg host "$host" --argjson format "$FORMAT" \
		--arg date "$(git -C "$repo_root" log -1 --format=%ct "$device_commit")" \
		'$ARGS.named' >"$s/setup.json"
	# Everything that the build is made from is in this directory, and how its
	# download is split, which makes no difference
	id=$(cd "$s" && find . -type f ! -name 'part*' -print0 | sort -z | xargs -0 sha256sum | sha256sum | cut -c1-16)
	jq --arg id "$id" '. + {id: $id}' "$s/setup.json" >"$WORK/setup.json"
	mv "$WORK/setup.json" "$s/setup.json"

	tar -C "$s" --sort=name --owner=0 --group=0 --mtime="@$SOURCE_TIME" -cf "$WORK/result/setup-$id.tar" .
	output setup "setup-$id.tar"
	output upload "$WORK/result/setup-$id.tar"
	output sizes "$WORK/sizes/project-sizes.json"
	{
		echo "### Android build \`setup-$id.tar\`"
		echo
		echo "To run one of the later workflows on its own for this build, give it that name."
		echo
		jq -r 'to_entries[] | "* \(.key): `\(.value)`"' "$s/setup.json"
	} | summary
}

# ---- The sources ----

# to_do <results> <JSON array>: those of an array whose result isn't there yet,
# results being the function that names it
to_do() {
	local item todo=()
	for item in $(jq -r '.[]' <<<"$2"); do
		if have "$("$1" "$item")"; then
			echo "$item is there already" >&2
		else
			todo+=("$item")
		fi
	done
	jq -nc '$ARGS.positional' --args -- "${todo[@]}"
}

# The parts to download, for the job matrix
parts() {
	output parts "$(to_do source_layer "$(jq -c '[.[].index]' "$WORK/setup/parts.json")")"
}

# source_part <part>
source_part() {
	local part=$1 name
	name=$(source_layer "$part")
	# googlesource.com turns runners away that ask for too much at once
	in_host -e "AOSP=$(setting aosp)" -e "MANIFEST_URL=$MANIFEST_URL" \
		-e "PART=$WORK/setup/part-$part.txt" -e "PINNED=$WORK/setup/pinned.xml" -- sh -ec '
		repo init -q --depth=1 -u "$MANIFEST_URL" -b "$AOSP" \
			--repo-url=file:///opt/repo --repo-rev=stable --no-repo-verify
		cp "$PINNED" .repo/manifests/pinned.xml
		repo init -q -m pinned.xml
		for try in 1 2 3 4; do
			xargs -a "$PART" repo sync -c -q --no-tags --no-clone-bundle --no-manifest-update \
				-j4 --retry-fetches=5 && exit
			sleep $((60 * try))
		done
		exit 1'
	df -h / | tail -n1
	# All but the history
	pack "$TOP" "$WORK/result/$name" "$SOURCE_TIME" -wildcards -e .repo '... .git'
	output upload "$WORK/result/$name"
}

# ---- Analysis ----

# What isn't in a repository, and the patches: a layer of its own
prepare_tree() {
	local kernel=$TOP/device/samsung/gts6lwifi-kernel
	sudo mkdir -p "$kernel" "$TOP/device/samsung/gts6lwifi-local"
	sudo cp -r "$WORK/setup/kernel/." "$kernel/"
	[ ! -f "$WORK/setup/adb_keys" ] ||
		sudo cp "$WORK/setup/adb_keys" "$TOP/device/samsung/gts6lwifi-local/"
	# setup.sh has git undo earlier changes, and the sources come without
	# their history: it gets one of its own, elsewhere
	in_host --network none -e "DEVICE=$DEVICE" -- sh -ec '
		"$DEVICE/patches/apply.sh"
		export GIT_DIR=/tmp/libcamera.git GIT_WORK_TREE="$PWD/external/libcamera-upstream"
		git init -q
		git add -A
		git commit -qm libcamera
		"$DEVICE/camera/libcamera/setup.sh"'
}

# Samsung's firmware, on the runners that need it. It never goes into a layer.
fetch_firmware() {
	local commit dir=$TOP/$BLOBS
	commit=$(setting firmware)
	[ -n "$commit" ] || return 0
	sudo mkdir -p "$dir"
	git init -q --bare "$WORK/firmware.git"
	git -C "$WORK/firmware.git" fetch -q --depth=1 \
		"https://x-access-token:$FIRMWARE_TOKEN@github.com/$FIRMWARE_REPOSITORY" "$commit"
	git -C "$WORK/firmware.git" archive "$commit" | sudo tar -x -C "$dir"
	[ -f "$dir/gts6lwifi-vendor.mk" ] ||
		die "Firmware" "$FIRMWARE_REPOSITORY has no gts6lwifi-vendor.mk: it needs what extract-files.sh writes"
	sudo find "$dir" -exec touch -h -d "@$SOURCE_TIME" {} +
}

# Has Soong and Kati write the ninja files, and makes the plan from them
analyze() {
	local tree analysis layers
	tree=$(tree_layer)
	analysis=$(analysis_layer)
	if [ -z "${EXPERIMENT:-}" ] && have "$tree" && have "$analysis"; then
		note "Analysis" "$analysis is there already"
		return
	fi
	mapfile -t layers < <(source_layers)
	fetch_all "$WORK/layers" "${layers[@]}"
	mount_tree "${layers[@]}"
	prepare_tree
	sudo umount "$TOP"
	pack "$upper" "$WORK/layers/$tree" "$SOURCE_TIME"

	mount_tree "${layers[@]}" "$tree"
	fetch_firmware
	in_host --network none \
		-e "LUNCH=$(setting lunch)" -e "GOALS=$(setting goals)" \
		-e "BUILD_DATETIME=$(setting date)" -e "BUILD_NUMBER=$(setting id)" \
		-e "CLANG=$(grep -oE '<project [^>]*path="prebuilts/clang/host/linux-x86"[^>]*' "$WORK/setup/pinned.xml" |
			grep -oE '[0-9a-f]{40}')" \
		-e "X_GOGC=${X_GOGC:-}" -e "X_ROOTS=${X_ROOTS:-}" -e "X_MISSING=${X_MISSING:-}" \
		-- /ci/analyze.sh
	[ -z "${EXPERIMENT:-}" ] || return 0
	# The results need the room
	sudo swapoff "$WORK/swap"
	sudo truncate -s 0 "$WORK/swap"
	sudo umount "$TOP"
	mv "$WORK/layers/$tree" "$WORK/result/"
	output tree "$WORK/result/$tree"
	pack_out "$analysis"
}

plan() {
	local analysis layer plan
	analysis=$(analysis_layer)
	layer=$(shard_layer plan)
	plan=$(plan_file)
	if have "$layer" && have "$plan"; then
		note "Plan" "$plan is there already"
		return
	fi
	fetch "$analysis" "$WORK/layers"
	mount_tree "$analysis"
	mkdir -p "$WORK/timings"
	! have build-timings.json || fetch build-timings.json "$WORK/timings"
	in_host --network none \
		-e "GOALS=$(setting goals)" -e "SHARDS=$(setting shards)" \
		-e "TIMINGS=$WORK/timings/build-timings.json" -e "PRIVATE=$BLOBS/" \
		-- /ci/plan.sh
	cp "$TOP/out/ci/plan.json" "$WORK/result/$plan"
	output plan "$WORK/result/$plan"
	sudo umount "$TOP"
	pack_out "$layer"
	jq -r '"### Plan", "",
		"\(.steps) steps, about \(.cost / 3600 | round) CPU hours", "",
		"| Shard | Steps | CPU hours |", "| --- | --- | --- |",
		(.waves[].shards[] | "| \(.name) | \(.steps) | \(.cost / 360 | round / 10) |"),
		"| packaging | | \(.packaging / 360 | round / 10) |"' "$WORK/result/$plan" | summary
}

# ---- Building ----

# shards <wave> [<shard>]: those to build of a wave, or only one, for the job matrix
shards() {
	local plan
	plan=$(plan_file)
	fetch "$plan" "$WORK"
	output shards "$(to_do shard_layer "$(jq -c --arg wave "$1" --arg shard "${2:-}" \
		'[.waves[] | select(.name == $wave) | .shards[].name | select($shard == "" or . == $shard)]' "$WORK/$plan")")"
}

# load_ccache: what all shards of the last build had in it. The next plan may give
# a file to another shard.
load_ccache() {
	local names name
	mapfile -t names < <(gh api "repos/$GITHUB_REPOSITORY/actions/artifacts?per_page=100" --jq \
		"[.artifacts[] | select((.name | startswith(\"ccache-\")) and $OWN) | .name] | unique[]")
	mkdir -p "$WORK/ccache"
	fetch_all "$WORK/ccache" "${names[@]}"
	for name in "${names[@]}"; do
		sudo tar -xf "$WORK/ccache/$name" -C "$CCACHE"
	done
	touch "$WORK/ccache.start"
}

# ninja's status, or 124 if the time was up
build_status=0

# build <shard> <wave> <target>...: sets build_status
build() {
	local shard=$1 wave=$2 layers analysis plan before partial
	shift 2
	analysis=$(analysis_layer)
	plan=$(plan_file)
	fetch "$plan" "$WORK"
	mapfile -t layers < <(source_layers)
	mapfile -t before < <(jq -r --arg w "$wave" --arg id "$(plan_id)" '
		(.waves | map(.name) | index($w)) as $n
		| .waves[:$n // (.waves | length)][].shards[] | "\(.name)-\($id).squashfs"' "$WORK/$plan")
	# What an earlier try had done
	partial=partial-$(shard_layer "$shard")
	if have "$partial"; then
		note "Going on" "where an earlier run of $shard stopped"
		before+=("$partial")
	fi
	fetch_all "$WORK/layers" "${layers[@]}" "$(tree_layer)" "$analysis" "$(shard_layer plan)" "${before[@]}"
	layers+=("$(tree_layer)" "$analysis" "$(shard_layer plan)" "${before[@]}")

	mount_tree "${layers[@]}"
	[ "$wave" != package ] || fetch_firmware
	merge_ninja_state "${layers[@]}"
	[ "$wave" = package ] || load_ccache
	df -h / | tail -n1
	# Leaves the job enough time to upload the results
	timeout --signal=INT --kill-after=10m "${BUILD_MINUTES:-280}m" \
		docker run --rm --init --privileged --hostname build-host --network none \
		-v "$TOP:$TOP" -v "$CCACHE:$CCACHE" -v "$here:/ci:ro" -w "$TOP" \
		android-host /ci/build.sh "$@" || build_status=$?
	df -h / | tail -n1
	output status "$build_status"
}

# pack_out <layer>: what this runner added to out
pack_out() {
	mkdir "$WORK/out-layer"
	sudo mv "$upper/out" "$WORK/out-layer/"
	# Without what steps that were stopped left behind
	pack "$WORK/out-layer" "$WORK/result/$1" "$OUT_TIME" -e out/soong/.temp
	output upload "$WORK/result/$1"
}

# compile <shard>
compile() {
	local shard=$1 name
	name=$(shard_layer "$shard")
	build "$shard" "${shard%-*}" "ci-$shard"
	sudo umount "$TOP"
	case $build_status in
	0) ;;
	124) warn "Time is up" "$shard isn't complete: the jobs that need the rest build it" ;;
	*) name=partial-$name ;;
	esac
	pack_out "$name"
	# Only what this build used: ccache sets the time of each file it finds
	(cd "$CCACHE" && sudo find . -type f -newer "$WORK/ccache.start" -print0) |
		sudo tar -C "$CCACHE" --null -T - -cf "$WORK/result/ccache-$shard.tar"
	output ccache "$WORK/result/ccache-$shard.tar"
}

package() {
	local product=$TOP/out/target/product/gts6lwifi images=$WORK/images image name
	name=gts6lwifi-images-$(setting id).tar.zst
	if [ -n "$(setting firmware)" ]; then name=$name.gpg; fi
	if have "$name"; then
		note "Images" "$name is there already"
		return
	fi
	build package package ci-all
	if [ "$build_status" -ne 0 ]; then
		sudo umount "$TOP"
		if [ -n "$(setting firmware)" ]; then
			warn "Not kept" "this part of the build has Samsung's firmware in it, and can't be uploaded"
		else
			pack_out "partial-$(shard_layer package)"
		fi
		return
	fi

	python3 -I "$here/timings.py" "$TOP/out/.ninja_log" >"$WORK/result/build-timings.json"
	output timings "$WORK/result/build-timings.json"
	mkdir "$images"
	for image in boot.img dtbo.img super_system.img; do
		[ -f "$product/$image" ] || die "No image" "the build made no $image"
		cp "$product/$image" "$images/"
	done
	# Samsung's own images end with it (see "Installing" in the README)
	printf SEANDROIDENFORCE >>"$images/boot.img"
	cp "$WORK"/setup/{pinned.xml,setup.json,kernel/kernelrelease.txt} "$images/"
	(cd "$images" && sha256sum -- *.img | tee SHA256SUMS)
	{
		printf '### Images\n\n```\n'
		cat "$images/SHA256SUMS"
		printf '```\n'
	} | summary
	tar -C "$images" --sort=name --owner=0 --group=0 --mtime="@$OUT_TIME" -c . |
		if [ -n "$(setting firmware)" ]; then
			zstd -T0 -q | gpg --batch --quiet --symmetric --cipher-algo AES256 \
				--passphrase-fd 3 3<<<"$IMAGE_PASSPHRASE"
		else
			zstd -T0 -q
		fi >"$WORK/result/$name"
	output upload "$WORK/result/$name"
}

# finish <status>: after the uploads, so that a failure keeps what was built
finish() {
	case ${1:-0} in
	0) ;;
	124) [ "${2:-}" != package ] || die "Time is up" "run this job again: it goes on where it stopped" ;;
	*) die "Build failed" "see the build step's log. What was built is kept: run this job again to go on" ;;
	esac
}

command=${1:-}
case $command in
init | prepare | load_host | load_setup | host | setup | parts | source_part | analyze | plan | shards | compile | package | finish)
	shift
	"$command" "$@"
	;;
*) die "Usage" "$0: no command '$command'" ;;
esac
