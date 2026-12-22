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
# Makes one image to write to the stock system partition of what lpmake
# writes for super: an image for each stock partition super spans, as large
# as the partition. The logical partitions follow each other from 1 MiB on,
# aligned to 1 MiB, and fit into the first: cut that after the last one, and
# stop if anything but zeros would be lost, or if the table doesn't have the
# names that the fstab gives init (each image's, without .img).
#
# trim-super.sh <lpdump> <lpmake's output directory> <image to make> <system.img> <vendor.img>

set -e

lpdump=$1
dir=$2
out=$3
shift 3

mib=1048576

# Whether a file holds only zeros from an offset on
zeros_from() {
    [ "$(tail -c "+$(($2 + 1))" "$1" | tr -d '\000' | head -c 1 | wc -c)" -eq 0 ]
}

end=1
expected=
for image; do
    end=$((end + ($(stat -c %s "$image") + mib - 1) / mib))
    expected="$expected$(basename "$image" .img) "
done
end=$((end * mib))

names=$("$lpdump" "$dir/super_system.img" |
    sed -n '/^Partition table:/,/^Super partition layout:/s/^  Name: //p' | tr '\n' ' ')
if [ "$names" != "$expected" ]; then
    echo "$0: the logical partitions are called ${names:-nothing}, not $expected" >&2
    exit 1
fi

if [ "$(stat -c %s "$dir/super_system.img")" -lt "$end" ]; then
    echo "$0: the logical partitions don't fit the stock system partition" >&2
    exit 1
fi
if ! zeros_from "$dir/super_system.img" "$end" || ! zeros_from "$dir/super_vendor.img" 0; then
    echo "$0: super isn't laid out as expected: see $dir" >&2
    exit 1
fi

truncate -s "$end" "$dir/super_system.img"
rm "$dir/super_vendor.img"
mv "$dir/super_system.img" "$out"
