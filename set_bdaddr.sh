#!/vendor/bin/sh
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

# The WCN3998 has no Bluetooth address of its own, so the kernel keeps it
# unconfigured until one is set. Give it the one Samsung's factory assigned
# to the tablet, as stock does.

# As stock names it: on the partition efs, mounted read-only (init.gts6lwifi.rc)
factory_file=/mnt/vendor/efs/bluetooth/bt_addr

# Print the factory's address. Fails if there is none, or not a usable one.
factory_address() {
	local address octet='[0-9A-Fa-f][0-9A-Fa-f]'

	# The file may not end in a newline, which read reports as a failure
	read -r address 2>/dev/null <"${factory_file}"

	# shellcheck disable=SC2254 # octet is a pattern
	case "${address}" in
	00:00:00:00:00:00 | [Ff][Ff]:[Ff][Ff]:[Ff][Ff]:[Ff][Ff]:[Ff][Ff]:[Ff][Ff])
		return 1
		;;
	${octet}:${octet}:${octet}:${octet}:${octet}:${octet})
		echo "${address}"
		;;
	*)
		return 1
		;;
	esac
}

# Print a random static address (the two top bits set), the same at every
# boot: from a hash of the serial number, which Samsung's serials (letters and
# digits) can't be used as directly, as db845c's set_bdaddr.sh does with its
# hexadecimal ones.
serial_address() {
	local serial hash

	serial=$(/vendor/bin/grep -o 'androidboot\.serialno=[^ ]*' /proc/cmdline |
		/vendor/bin/cut -d= -f2)
	[ -n "${serial}" ] || return 1

	# mksh's echo takes -n
	hash=$(echo -n "gts6lwifi-bt:${serial}" | /vendor/bin/md5sum |
		/vendor/bin/cut -c1-10)
	echo "c0${hash}" | /vendor/bin/sed 's/\(..\)/\1:/g; s/:$//'
}

addr=$(factory_address || serial_address) || exit 1

/vendor/bin/hw/bdaddr "${addr}"
