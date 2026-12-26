#!/bin/sh
# Installs this device's Android build of upstream libcamera (overlay/) into
# the libcamera checkout that local_manifest.xml adds. Run it from the top
# of the AOSP tree after each repo sync of that checkout:
#
#   device/samsung/gts6lwifi/camera/libcamera/setup.sh
#
# It copies the Android.bp files (overlay/**/Android.bp.in, named so that
# Soong doesn't read them here), the device's sources (overlay/gts6lwifi),
# the template precompiler, and the __init__.py files the mojo tools'
# directories lack: git sees them as untracked files. Then it applies the
# patches to upstream's own files (patches/external/libcamera-upstream), in
# the order of their names. It can run again: it first puts upstream's files
# back as they were, so changes made to them in the checkout are lost.

set -e

dst=${1:-external/libcamera-upstream}
here=$(dirname "$(readlink -f "$0")")
src=$here/overlay
patches=$(readlink -f "$here/../../patches/external/libcamera-upstream")

if [ ! -f "$dst/meson.build" ]; then
	echo "$0: no libcamera checkout in $dst (see local_manifest.xml)" >&2
	exit 1
fi
if ! grep -q "version : '0.8.0'" "$dst/meson.build"; then
	echo "$0: $dst isn't libcamera 0.8.0, which overlay/ is for" >&2
	exit 1
fi

(cd "$src" && find . -name Android.bp.in) | while read -r bp; do
	cp "$src/$bp" "$dst/${bp%.in}"
done

mkdir -p "$dst/gts6lwifi"
cp "$src"/gts6lwifi/*.cpp "$dst/gts6lwifi/"
cp "$src/utils/codegen/ipc/precompile_templates.py" "$dst/utils/codegen/ipc/"

for dir in mojo mojo/public mojo/public/tools mojo/public/tools/bindings \
	   mojo/public/tools/mojom; do
	: > "$dst/utils/codegen/ipc/$dir/__init__.py"
done

git -C "$dst" checkout -q -- .
for patch in "$patches"/*.patch; do
	[ -f "$patch" ] || continue
	# Files that it added the last time
	git -C "$dst" apply --summary "$patch" |
		sed -n 's/^ create mode [0-7]* //p' |
		while read -r file; do rm -f "$dst/$file"; done
	if ! git -C "$dst" apply "$patch"; then
		echo "$0: $(basename "$patch") doesn't apply" >&2
		exit 1
	fi
done

echo "libcamera's Android build is in $dst"
