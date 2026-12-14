/*
 * Copyright 2026, rations.
 * Distributed under the terms of the MIT License.
 * SPDX-License-Identifier: MIT
 *
 * The cursor ioctls are the master's only (A2 note 4). Opens the display
 * node as a second client (app_server stays master), reads the cursor
 * plane's size, and sends DRM_IOCTL_MODE_CURSOR to the first CRTC: once
 * malformed (no flags) and once well formed (a move). Both must be refused
 * with EACCES before they reach the handler (drm_ioctl.c:690, DRM_MASTER).
 * If the second were taken, app_server's pointer would jump to the top-left
 * corner until the mouse moves: nothing else changes.
 *
 * a2_cursor /dev/graphics/<node>
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <xf86drm.h>
#include <xf86drmMode.h>


static int
try_cursor(int fd, unsigned crtc, unsigned flags, const char* what)
{
	struct drm_mode_cursor request;
	memset(&request, 0, sizeof(request));
	request.flags = flags;
	request.crtc_id = crtc;
	int ret = drmIoctl(fd, DRM_IOCTL_MODE_CURSOR, &request);
	int error = errno;
	if (ret == 0) {
		printf("%s: taken (FAIL: a second client moved the cursor)\n", what);
		return 1;
	}
	printf("%s: refused, %s (%s)\n", what, strerror(error),
		error == EACCES ? "ok" : "FAIL: not EACCES");
	return error == EACCES ? 0 : 1;
}


int
main(int argc, char** argv)
{
	if (argc != 2) {
		fprintf(stderr, "usage: %s /dev/graphics/<node>\n", argv[0]);
		return 2;
	}
	int fd = open(argv[1], O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		fprintf(stderr, "open %s: %s\n", argv[1], strerror(errno));
		return 2;
	}

	uint64_t width = 0, height = 0;
	if (drmGetCap(fd, DRM_CAP_CURSOR_WIDTH, &width) != 0
		|| drmGetCap(fd, DRM_CAP_CURSOR_HEIGHT, &height) != 0)
		printf("cursor size: %s\n", strerror(errno));
	else
		printf("cursor plane: up to %llux%llu\n", (unsigned long long)width,
			(unsigned long long)height);

	drmModeResPtr resources = drmModeGetResources(fd);
	if (resources == NULL || resources->count_crtcs < 1) {
		fprintf(stderr, "no CRTCs: %s\n", strerror(errno));
		close(fd);
		return 2;
	}
	unsigned crtc = resources->crtcs[0];
	drmModeFreeResources(resources);

	int failures = try_cursor(fd, crtc, 0, "no flags");
	failures += try_cursor(fd, crtc, DRM_MODE_CURSOR_MOVE, "a move");
	close(fd);
	printf("%s\n", failures == 0 ? "PASS" : "FAIL");
	return failures == 0 ? 0 : 1;
}
