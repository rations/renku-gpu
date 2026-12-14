/*
 * Copyright 2026, rations.
 * Distributed under the terms of the MIT License.
 * SPDX-License-Identifier: MIT
 *
 * Does the display node deliver DRM events through select() and read()?
 * Opens the node as a second client (app_server stays master), asks for
 * vblank events on each active CRTC one at a time, waits for each with
 * select() and reads it with drmHandleEvent(). Never sets a mode or flips.
 * PASS when every event arrives within 100 ms, in order, about one
 * refresh apart.
 *
 * a1_events /dev/graphics/<node> [count]
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/time.h>
#include <unistd.h>

#include <OS.h>

#include <xf86drm.h>
#include <xf86drmMode.h>


struct state {
	int			got;
	unsigned	last_sequence;
	bigtime_t	last_time;
	bigtime_t	max_gap;
	bigtime_t	sum_gap;
	int			out_of_order;
};


static void
vblank_handler(int fd, unsigned int sequence, unsigned int sec,
	unsigned int usec, void* data)
{
	struct state* s = (struct state*)data;
	bigtime_t now = system_time();
	if (s->got > 0) {
		bigtime_t gap = now - s->last_time;
		if (gap > s->max_gap)
			s->max_gap = gap;
		s->sum_gap += gap;
		if (sequence <= s->last_sequence)
			s->out_of_order++;
	}
	s->last_sequence = sequence;
	s->last_time = now;
	s->got++;
	(void)fd; (void)sec; (void)usec;
}


static int
queue_vblank(int fd, int index, struct state* s)
{
	drmVBlank vbl;
	memset(&vbl, 0, sizeof(vbl));
	unsigned type = DRM_VBLANK_RELATIVE | DRM_VBLANK_EVENT;
	if (index == 1)
		type |= DRM_VBLANK_SECONDARY;
	else if (index > 1)
		type |= ((unsigned)index << DRM_VBLANK_HIGH_CRTC_SHIFT)
			& DRM_VBLANK_HIGH_CRTC_MASK;
	vbl.request.type = (drmVBlankSeqType)type;
	vbl.request.sequence = 1;
	/* comes back as the handler's data */
	vbl.request.signal = (unsigned long)s;
	return drmWaitVBlank(fd, &vbl);
}


int
main(int argc, char** argv)
{
	if (argc < 2 || argc > 3) {
		fprintf(stderr, "usage: %s /dev/graphics/<node> [count]\n", argv[0]);
		return 2;
	}
	int count = argc == 3 ? atoi(argv[2]) : 60;
	if (count < 2 || count > 600)
		count = 60;

	int fd = open(argv[1], O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		fprintf(stderr, "open %s: %s\n", argv[1], strerror(errno));
		return 1;
	}

	drmModeResPtr res = drmModeGetResources(fd);
	if (res == NULL) {
		fprintf(stderr, "drmModeGetResources: %s\n", strerror(errno));
		return 1;
	}

	int failures = 0, tested = 0;
	for (int i = 0; i < res->count_crtcs; i++) {
		drmModeCrtcPtr crtc = drmModeGetCrtc(fd, res->crtcs[i]);
		if (crtc == NULL)
			continue;
		int active = crtc->mode_valid;
		unsigned id = crtc->crtc_id;
		drmModeFreeCrtc(crtc);
		if (!active)
			continue;
		tested++;

		struct state s;
		memset(&s, 0, sizeof(s));
		drmEventContext context;
		memset(&context, 0, sizeof(context));
		context.version = 2;
		context.vblank_handler = vblank_handler;

		int timeouts = 0, errors = 0;
		bigtime_t start = system_time();
		for (int n = 0; n < count && timeouts == 0 && errors == 0; n++) {
			if (queue_vblank(fd, i, &s) != 0) {
				fprintf(stderr, "CRTC %u: queue: %s\n", id, strerror(errno));
				errors++;
				break;
			}
			fd_set set;
			FD_ZERO(&set);
			FD_SET(fd, &set);
			struct timeval timeout = { 0, 100000 };
			int ready = select(fd + 1, &set, NULL, NULL, &timeout);
			if (ready == 0) {
				fprintf(stderr, "CRTC %u: event %d: no event in 100 ms\n",
					id, n);
				timeouts++;
			} else if (ready < 0) {
				fprintf(stderr, "CRTC %u: select: %s\n", id, strerror(errno));
				errors++;
			} else if (drmHandleEvent(fd, &context) != 0) {
				fprintf(stderr, "CRTC %u: read: %s\n", id, strerror(errno));
				errors++;
			}
		}
		bigtime_t elapsed = system_time() - start;

		printf("CRTC %u (index %d): %d of %d events in %.2f s, mean gap %.2f ms,"
			" longest %.2f ms, out of order %d\n", id, i, s.got, count,
			elapsed / 1e6, s.got > 1 ? s.sum_gap / 1000.0 / (s.got - 1) : 0.0,
			s.max_gap / 1000.0, s.out_of_order);
		if (s.got != count || timeouts || errors || s.out_of_order
			|| s.max_gap > 50000)
			failures++;
	}
	drmModeFreeResources(res);
	close(fd);

	if (tested == 0) {
		printf("no active CRTC\n");
		return 1;
	}
	printf("%s\n", failures == 0 ? "PASS" : "FAIL");
	return failures == 0 ? 0 : 1;
}
