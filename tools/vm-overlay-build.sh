#!/usr/bin/env bash
# Copyright 2026, rations.
# Distributed under the terms of the MIT License.
# SPDX-License-Identifier: MIT
#
# Build Mesa's overlay layer (VK_LAYER_MESA_overlay, with the RenkuOS
# temperatures) on the build VM, and stage it for tools/userland-install.sh.
#
#   tools/vm-overlay-build.sh <mesa dev tree> <vm mesa tree> <stage> [build host]
#
# Copies only src/vulkan/overlay-layer/ of the dev tree into the VM's copy of
# the same tree (the rest must already match), configures build-overlay there
# once, and builds only the layer's library and manifest, so no other build
# directory is touched. <stage> gets add-ons/vulkan/explicit_layer.d/ with the
# manifest pointing next to it, the library stripped of debug info as RenkuOS
# strips, and SHA256SUMS. [build host] is an ssh host alias; it defaults to
# RENKU_BUILD_HOST from tools/local.conf.
#
# The Vulkan loader looks for explicit layers in each add-ons directory's
# vulkan/explicit_layer.d (Vulkan-Loader's loader.c, find_paths_etc with
# B_FIND_PATH_ADD_ONS_DIRECTORY), and joins a relative library_path to the
# manifest's directory.
set -euo pipefail
. "$(dirname "$0")/common.sh"

devTree=${1:-}; vmTree=${2:-}; stage=${3:-}
load_conf
vm=${4:-${RENKU_BUILD_HOST:-}}
[ -n "$vm" ] || die "no build host given and RENKU_BUILD_HOST is not set"
[ -d "$devTree/src/vulkan/overlay-layer" ] || die "no overlay layer in '$devTree'"
[ -n "$vmTree" ] && [ -n "$stage" ] || die "usage: $0 <mesa dev tree> <vm mesa tree> <stage> [build host]"

rsync -a "$devTree/src/vulkan/overlay-layer/" "$vm:$vmTree/src/vulkan/overlay-layer/"

ssh "$vm" "vmTree='$vmTree' bash -s" <<'EOF'
set -eu
export LIBRARY_PATH="%A/lib:/boot/home/config/non-packaged/lib:/boot/home/config/lib:/boot/system/non-packaged/lib:/boot/system/lib"
cd "$vmTree"
# The RenkuOS libdrm's build tree, as RADV's build directory uses it.
libdrm=$(ls -d "$(dirname "$vmTree")"/libdrm-*-renku/build/meson-uninstalled 2>/dev/null | head -1)
[ -n "$libdrm" ] || { echo "no RenkuOS libdrm build next to $vmTree"; exit 1; }
export PKG_CONFIG_PATH="$libdrm"
if [ ! -d build-overlay ]; then
	# RADV is named only because Mesa builds its Vulkan layers only with a
	# Vulkan driver (meson.build: with_any_vk); only the layer is built.
	# nodownload: never fetch a fallback (an upstream libdrm) from the net.
	meson setup build-overlay --buildtype=debugoptimized \
		--prefix=/boot/system/non-packaged -Dplatforms=haiku \
		-Dvulkan-drivers=amd -Dgallium-drivers= -Dvulkan-layers=overlay \
		-Dtools= --wrap-mode=nodownload
fi
# The manifest is written by meson at configure time (configure_file), not
# by ninja.
ninja -C build-overlay src/vulkan/overlay-layer/libVkLayer_MESA_overlay.so
test -f build-overlay/src/vulkan/overlay-layer/VkLayer_MESA_overlay.json
EOF

out="$stage/add-ons/vulkan/explicit_layer.d"
rm -rf "$stage" && mkdir -p "$out"
scp -q "$vm:$vmTree/build-overlay/src/vulkan/overlay-layer/libVkLayer_MESA_overlay.so" "$out/"
scp -q "$vm:$vmTree/build-overlay/src/vulkan/overlay-layer/VkLayer_MESA_overlay.json" "$out/"
# The installed manifest names the bare file name; make it relative to the
# manifest's directory.
sed -i 's|"library_path": "libVkLayer_MESA_overlay.so"|"library_path": "./libVkLayer_MESA_overlay.so"|' \
	"$out/VkLayer_MESA_overlay.json"
grep -q '"\./libVkLayer_MESA_overlay.so"' "$out/VkLayer_MESA_overlay.json" \
	|| die "manifest library_path not as expected"
ssh "$vm" "strip --strip-debug -o /tmp/libVkLayer_MESA_overlay.so \
	'$vmTree/build-overlay/src/vulkan/overlay-layer/libVkLayer_MESA_overlay.so'"
scp -q "$vm:/tmp/libVkLayer_MESA_overlay.so" "$out/"
(cd "$stage" && find . -type f ! -name SHA256SUMS | sed 's|^\./||' | sort \
	| xargs sha256sum > SHA256SUMS)
cat "$stage/SHA256SUMS"
