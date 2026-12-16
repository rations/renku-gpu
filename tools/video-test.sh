#!/bin/bash
# Copyright 2026, rations.
# Distributed under the terms of the MIT License.
# SPDX-License-Identifier: MIT
#
# M12's decode and encode tests (docs/design/M12-video.md, section 6), run on the test
# machine itself, with an FFmpeg built with Vulkan (the ffmpeg9 recipe) unpacked into a
# folder, and the clips from tools/video-clips.sh.
#
#   video-test.sh <ffmpeg dir> <clips dir> <out dir> [decode|encode|damaged|all]
#
# <ffmpeg dir> holds bin/ffmpeg and lib/. Results and FFmpeg's messages go into <out dir>.
#
# decode   Each clip is decoded twice: by FFmpeg's software decoder and by Vulkan Video.
#          Both outputs are hashed frame by frame (-f framemd5) as NV12 (8 bits) or P010
#          (10 bits); the clip passes when every frame's hash is the same. Decoding these
#          codecs is exactly specified, so a working decoder matches bit for bit.
#          The Vulkan run asks for Vulkan frames and downloads them (hwdownload). FFmpeg
#          silently decodes in software when no hardware format matches
#          (fftools/ffmpeg_dec.c:1376 in FFmpeg 9.1), but hwdownload takes only hardware
#          frames (libavfilter/vf_hwdownload.c:44, :61), so that fallback fails the run
#          rather than passing it.
# encode   testsrc2 at 1920x1080, 30 frames per second, 2 s, is encoded by each Vulkan
#          encoder at a 4 Mbit/s target. The file must decode in software to 60 frames,
#          with an average PSNR against the source of at least MIN_PSNR. FFmpeg's CPU
#          encoders give 42-45 dB on this source at their defaults, and x264 38.9 dB at
#          about 2.5 Mbit/s; a broken encoder gives well under 20 dB.
# damaged  The damaged H.264 stream is decoded with Vulkan under a 30 s limit. It may decode
#          wrongly or fail; the machine must not hang. Then a good clip is decoded again,
#          and must still match.
#
# The load: a few seconds of decoding or encoding at a time, with PAUSE seconds between.
# GPU temperatures and power are read before, between and after the steps.

set -u
ffdir=${1:?usage: video-test.sh <ffmpeg dir> <clips dir> <out dir> [decode|encode|damaged|all]}
clips=${2:?}
out=${3:?}
what=${4:-all}
MIN_PSNR=${MIN_PSNR:-35}
PAUSE=${PAUSE:-5}
FF="$ffdir/bin/ffmpeg"
export LIBRARY_PATH="$ffdir/lib:%A/lib:/boot/home/config/non-packaged/lib:/boot/home/config/lib:/boot/system/non-packaged/lib:/boot/system/lib"
mkdir -p "$out"
fails=0

ff() { "$FF" -hide_banner -nostdin "$@"; }
hashes() { grep -v '^#' | awk -F, '{gsub(/ /, "", $6); print $6}'; }
fmt_of() { case $1 in *10bit*) echo p010le ;; *) echo nv12 ;; esac; }
sensors() {
	echo "-- sensors ($1)"
	for t in /dev/power/amdgpu_thermal/*; do
		[ -e "$t" ] && echo "$t: $(tr -s ' \n' ' ' < "$t")"
	done
}
pause() { sleep "$PAUSE"; sensors "after $1"; }
result() { echo "$1"; echo "$1" >> "$out/results.txt"; case $1 in FAIL*) fails=$((fails + 1)) ;; esac; }

# decode_one <clip> <log name>: 0 when Vulkan's frames match software's
decode_one() {
	local c=$1 n=$2 fmt sw hw
	fmt=$(fmt_of "$c")
	ff -i "$c" -fps_mode passthrough -vf "format=$fmt" -f framemd5 - 2> "$out/$n.sw.log" \
		| hashes > "$out/$n.sw.md5"
	ff -init_hw_device vulkan=vk -hwaccel vulkan -hwaccel_device vk \
		-hwaccel_output_format vulkan -i "$c" -fps_mode passthrough \
		-vf "hwdownload,format=$fmt" -f framemd5 - 2> "$out/$n.vk.log" \
		| hashes > "$out/$n.vk.md5"
	sw=$(wc -l < "$out/$n.sw.md5")
	hw=$(wc -l < "$out/$n.vk.md5")
	if [ "$sw" -gt 0 ] && cmp -s "$out/$n.sw.md5" "$out/$n.vk.md5"; then
		result "PASS decode $n: $hw of $sw frames match"
	else
		result "FAIL decode $n: software $sw frames, Vulkan $hw, first differing frame $(
			diff "$out/$n.sw.md5" "$out/$n.vk.md5" | head -1)"
		return 1
	fi
}

do_decode() {
	local c
	for c in "$clips"/*.mkv "$clips"/*.webm; do
		decode_one "$c" "$(basename "${c%.*}")"
		pause "$(basename "$c")"
	done
}

do_encode() {
	local e src n p frames sz dec
	src="testsrc2=size=1920x1080:rate=30:duration=2"
	for e in h264_vulkan hevc_vulkan av1_vulkan; do
		n="enc-$e"
		rm -f "$out/$n.mkv"
		if ! ff -init_hw_device vulkan=vk -filter_hw_device vk -f lavfi -i "$src" \
			-vf "format=nv12,hwupload" -c:v "$e" -b:v 4M "$out/$n.mkv" \
			2> "$out/$n.log"; then
			result "FAIL encode $e: ffmpeg failed, $(tail -1 "$out/$n.log")"
			pause "$e"
			continue
		fi
		case $e in av1_*) dec="-c:v libdav1d" ;; *) dec="" ;; esac
		frames=$(ff $dec -i "$out/$n.mkv" -fps_mode passthrough -f framemd5 - \
			2> "$out/$n.dec.log" | hashes | wc -l)
		p=$(ff $dec -i "$out/$n.mkv" -f lavfi -i "$src" -lavfi \
			"[0:v]format=yuv420p,settb=1/30,setpts=N[a];[1:v]format=yuv420p,settb=1/30,setpts=N[b];[a][b]psnr" \
			-f null - 2>&1 | grep -o 'average:[0-9.inf]*' | tail -1 | cut -d: -f2)
		sz=$(stat -c %s "$out/$n.mkv")
		if [ "$frames" = 60 ] && [ -n "$p" ] &&
			awk -v p="$p" -v m="$MIN_PSNR" 'BEGIN { exit !(p == "inf" || p + 0 >= m) }'; then
			result "PASS encode $e: $sz bytes, $frames frames, PSNR $p dB"
		else
			result "FAIL encode $e: $sz bytes, $frames frames, PSNR ${p:-none} dB (min $MIN_PSNR)"
		fi
		pause "$e"
	done
}

do_damaged() {
	local rc frames
	timeout 30 "$FF" -hide_banner -nostdin -init_hw_device vulkan=vk -hwaccel vulkan \
		-hwaccel_device vk -hwaccel_output_format vulkan -i "$clips/h264-damaged.h264" \
		-vf "hwdownload,format=nv12" -f framemd5 - 2> "$out/damaged.log" \
		| hashes > "$out/damaged.md5"
	rc=${PIPESTATUS[0]}
	frames=$(wc -l < "$out/damaged.md5")
	if [ "$rc" = 124 ]; then
		result "FAIL damaged: still running after 30 s"
	else
		result "DONE damaged: exit $rc, $frames frames (any result is allowed)"
	fi
	pause damaged
	decode_one "$clips/h264-1080p-8bit.mkv" h264-1080p-8bit-after-damaged
}

{
	echo "video-test $(date -u +%Y-%m-%dT%H:%M:%SZ) $(uname -a)"
	echo "$(ff -version | head -1)"
} > "$out/results.txt"
cat "$out/results.txt"
sensors before
case $what in
	decode) do_decode ;;
	encode) do_encode ;;
	damaged) do_damaged ;;
	all) do_decode; do_encode; do_damaged ;;
	*) echo "unknown step: $what" >&2; exit 2 ;;
esac
echo "failures: $fails" | tee -a "$out/results.txt"
[ "$fails" = 0 ]
