#!/usr/bin/env bash
# Copyright 2026, rations.
# Distributed under the terms of the MIT License.
# SPDX-License-Identifier: MIT
#
# Make the decode test clips for M12 (docs/design/M12-video.md, section 6) from FFmpeg's
# generated test pattern (testsrc2), so no outside file is needed. Runs on any machine whose
# FFmpeg has libx264, libx265, libvpx-vp9 and libsvtav1. RenkuOSPorts' FFmpeg has only the
# VP9 one, so the clips are made elsewhere and copied over.
#
#   tools/video-clips.sh <dir>
#
# Writes the clips and SHA256SUMS (with the FFmpeg version used) into <dir>, which must not
# exist yet. Each clip is 2 s at 30 frames per second; the 4K one is 1 s.
#
# The codecs and depths follow what Mesa's VCN decoder offers on VCN 5.0.0
# (mesa-26.3.1 src/amd/common/ac_video.c:288-346): H.264 up to 4096x4096, HEVC Main and
# Main 10, VP9 profiles 0 and 2, AV1 main at 8 and 10 bits.
#
# h264-damaged.h264 is h264-1080p-8bit as a raw Annex B stream with 4 KiB in the middle
# overwritten, for the "a damaged clip must not hang the machine" step.

set -eu
dir=${1:?usage: tools/video-clips.sh <dir>}
[ ! -e "$dir" ] || { echo "$dir exists" >&2; exit 1; }
for e in libx264 libx265 libvpx-vp9 libsvtav1; do
	ffmpeg -hide_banner -encoders 2>/dev/null | grep -q " $e " ||
		{ echo "this ffmpeg has no $e encoder" >&2; exit 1; }
done
mkdir -p "$dir"
cd "$dir"

src() { echo "testsrc2=size=$1:rate=30:duration=$2"; }
make() {
	local out=$1 size=$2 dur=$3; shift 3
	ffmpeg -hide_banner -loglevel error -nostdin -f lavfi -i "$(src "$size" "$dur")" \
		-an "$@" "$out"
	echo "made $out"
}

make h264-1080p-8bit.mkv  1920x1080 2 -c:v libx264 -profile:v high -pix_fmt yuv420p
make hevc-1080p-8bit.mkv  1920x1080 2 -c:v libx265 -profile:v main -pix_fmt yuv420p \
	-x265-params log-level=error
make hevc-1080p-10bit.mkv 1920x1080 2 -c:v libx265 -profile:v main10 -pix_fmt yuv420p10le \
	-x265-params log-level=error
make vp9-1080p-8bit.webm  1920x1080 2 -c:v libvpx-vp9 -pix_fmt yuv420p -b:v 4M \
	-deadline realtime -cpu-used 8
make vp9-1080p-10bit.webm 1920x1080 2 -c:v libvpx-vp9 -pix_fmt yuv420p10le -b:v 4M \
	-deadline realtime -cpu-used 8
make av1-1080p-8bit.mkv   1920x1080 2 -c:v libsvtav1 -pix_fmt yuv420p -preset 10
make av1-1080p-10bit.mkv  1920x1080 2 -c:v libsvtav1 -pix_fmt yuv420p10le -preset 10
make hevc-2160p-8bit.mkv  3840x2160 1 -c:v libx265 -profile:v main -pix_fmt yuv420p \
	-x265-params log-level=error

# The damaged stream: a fixed pattern (0xA5) over 4 KiB at the middle of the raw stream.
ffmpeg -hide_banner -loglevel error -nostdin -i h264-1080p-8bit.mkv -c copy -bsf:v \
	h264_mp4toannexb -f h264 h264-damaged.h264
size=$(stat -c %s h264-damaged.h264)
head -c 4096 /dev/zero | tr '\0' '\245' |
	dd of=h264-damaged.h264 bs=1 seek=$((size / 2)) conv=notrunc status=none
echo "made h264-damaged.h264 (4096 bytes at $((size / 2)) overwritten)"

{
	echo "# $(ffmpeg -hide_banner -version | head -1)"
	sha256sum -- *.mkv *.webm *.h264
} > SHA256SUMS
cat SHA256SUMS
