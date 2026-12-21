#!/usr/bin/env bash
# Copyright 2026, rations.
# Distributed under the terms of the MIT License.
# SPDX-License-Identifier: MIT
#
# Build RADV from a commit of the Mesa dev tree on the build VM, in a tree of its
# own, and stage it for a test run that picks it with VK_DRIVER_FILES.
#
#   tools/vm-radv-build.sh <mesa dev tree> <commit> <vm mesa tree> <stage> [build host]
#
# <commit> is exported with git archive into <vm mesa tree>, which must not exist
# yet, unless it is this script's earlier tree of the same commit (its
# .renku-commit), which is built again: no other tree is touched. RADV is
# configured there with the options the earlier RADV builds used (RADV only, no
# GL, no LLVM, video-codecs=all, debugoptimized, so assertions stay on) against
# the RenkuOS libdrm's build tree next to it, and only libvulkan_radeon.so and
# its ICD manifest are built. <stage> gets the library stripped of debug info as
# RenkuOS strips, the ICD manifest naming it as ./libvulkan_radeon.so, and
# SHA256SUMS. [build host] is an ssh host alias; it defaults to RENKU_BUILD_HOST
# from tools/local.conf.
#
# The Vulkan loader joins a manifest's library_path that has a path separator to
# the manifest's directory, so the stage works from wherever it is copied.
set -euo pipefail
. "$(dirname "$0")/common.sh"

devTree=${1:-}; commit=${2:-}; vmTree=${3:-}; stage=${4:-}
load_conf
vm=${5:-${RENKU_BUILD_HOST:-}}
[ -n "$vm" ] || die "no build host given and RENKU_BUILD_HOST is not set"
[ -n "$commit" ] && [ -n "$vmTree" ] && [ -n "$stage" ] \
	|| die "usage: $0 <mesa dev tree> <commit> <vm mesa tree> <stage> [build host]"
[ -d "$devTree/src/amd/vulkan" ] || die "no RADV in '$devTree'"
sha=$(git -C "$devTree" rev-parse --verify "$commit^{commit}") || die "no commit '$commit'"

if ssh "$vm" "test -e '$vmTree'"; then
	have=$(ssh "$vm" "cat '$vmTree/.renku-commit' 2>/dev/null" || true)
	[ "$have" = "$sha" ] || die "$vm:$vmTree exists and is not this script's tree of $sha"
else
	ssh "$vm" "mkdir -p '$vmTree'"
	git -C "$devTree" archive --format=tar "$sha" | ssh "$vm" "tar -x -C '$vmTree'"
	echo "$sha" | ssh "$vm" "cat > '$vmTree/.renku-commit'"
fi

ssh "$vm" "vmTree='$vmTree' bash -s" <<'EOF'
set -eu
export LIBRARY_PATH="%A/lib:/boot/home/config/non-packaged/lib:/boot/home/config/lib:/boot/system/non-packaged/lib:/boot/system/lib"
cd "$vmTree"
libdrm=$(ls -d "$(dirname "$vmTree")"/libdrm-*-renku/build/meson-uninstalled 2>/dev/null | head -1)
[ -n "$libdrm" ] || { echo "no RenkuOS libdrm build next to $vmTree"; exit 1; }
export PKG_CONFIG_PATH="$libdrm"
# nodownload: never fetch a fallback (an upstream libdrm) from the net.
[ -d build-radv ] || meson setup build-radv --buildtype=debugoptimized -Dplatforms=haiku \
	-Dvulkan-drivers=amd -Dgallium-drivers= -Dopengl=false -Degl=disabled \
	-Dglvnd=disabled -Dglx=disabled -Dgles1=disabled -Dgles2=disabled \
	-Dllvm=disabled -Damd-use-llvm=false -Dvideo-codecs=all --wrap-mode=nodownload \
	> build-radv-setup.log 2>&1 || { tail -30 build-radv-setup.log; exit 1; }
# The manifest is the custom target radeon_icd (src/amd/vulkan/meson.build),
# named radeon_icd.<cpu>.json.
icd=$(ninja -C build-radv -t targets all | grep -o '^src/amd/vulkan/radeon_icd\.[^:]*\.json' | head -1)
[ -n "$icd" ] || { echo "no radeon_icd target in build-radv"; exit 1; }
ninja -C build-radv src/amd/vulkan/libvulkan_radeon.so "$icd" > build-radv.log 2>&1 \
	|| { tail -40 build-radv.log; exit 1; }
test -f "build-radv/$icd"
strip --strip-debug -o build-radv/libvulkan_radeon.stripped.so \
	build-radv/src/amd/vulkan/libvulkan_radeon.so
EOF

rm -rf "$stage" && mkdir -p "$stage"
scp -q "$vm:$vmTree/build-radv/libvulkan_radeon.stripped.so" "$stage/libvulkan_radeon.so"
icd=$(ssh "$vm" "ls '$vmTree'/build-radv/src/amd/vulkan/radeon_icd.*.json | head -1")
scp -q "$vm:$icd" "$stage/radeon_icd.json"
sed -i -E 's|"library_path": *"[^"]*"|"library_path": "./libvulkan_radeon.so"|' "$stage/radeon_icd.json"
grep -q '"library_path": "\./libvulkan_radeon.so"' "$stage/radeon_icd.json" \
	|| die "ICD manifest library_path not as expected"
echo "$sha" > "$stage/COMMIT"
(cd "$stage" && find . -type f ! -name SHA256SUMS | sed 's|^\./||' | sort \
	| xargs sha256sum > SHA256SUMS)
cat "$stage/SHA256SUMS"
