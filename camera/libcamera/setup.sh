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
# directories lack. Nothing upstream is changed: repo sync leaves the
# copies, which git sees as untracked files.

set -e

dst=${1:-external/libcamera-upstream}
src=$(dirname "$(readlink -f "$0")")/overlay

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

echo "libcamera's Android build is in $dst"
