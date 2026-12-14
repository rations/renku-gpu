/*
 * Copyright 2026, rations.
 * Distributed under the terms of the MIT License.
 * SPDX-License-Identifier: MIT
 *
 * Opens one small BDirectWindow and reports whether app_server gives it
 * direct mode: a DirectConnected() call with B_DIRECT_START within a few
 * seconds. Nothing is drawn into the screen's memory; the window closes
 * by itself. Exit status 0 when the answer is the expected one:
 *   a4_direct granted   (a driver whose screen memory can be shared)
 *   a4_direct refused   (amdgpu's KMS front buffer, A4)
 */

#include <Application.h>
#include <DirectWindow.h>
#include <OS.h>

#include <stdio.h>
#include <string.h>


static const bigtime_t kWait = 3000000;


class ProbeWindow : public BDirectWindow {
public:
	ProbeWindow(sem_id started)
		:
		BDirectWindow(BRect(100, 100, 299, 199), "a4_direct",
			B_TITLED_WINDOW, B_NOT_RESIZABLE | B_NOT_ZOOMABLE),
		fStarted(started),
		fSeen(false)
	{
	}

	virtual void DirectConnected(direct_buffer_info* info)
	{
		if ((info->buffer_state & B_DIRECT_MODE_MASK) == B_DIRECT_START
			&& !fSeen) {
			fSeen = true;
			printf("DirectConnected: B_DIRECT_START, bits_area %" B_PRId32
				", %" B_PRIu32 " bpp, %" B_PRId32 " bytes per row, %" B_PRIu32
				" clip rects\n", info->bits_area, info->bits_per_pixel,
				info->bytes_per_row, info->clip_list_count);
			release_sem(fStarted);
		}
		BDirectWindow::DirectConnected(info);
	}

private:
	sem_id	fStarted;
	bool	fSeen;
};


int
main(int argc, char** argv)
{
	if (argc != 2 || (strcmp(argv[1], "granted") != 0
			&& strcmp(argv[1], "refused") != 0)) {
		fprintf(stderr, "usage: %s granted|refused\n", argv[0]);
		return 2;
	}
	bool expectGranted = strcmp(argv[1], "granted") == 0;

	BApplication app("application/x-vnd.renku-gpu-a4-direct");
	printf("SupportsWindowMode: %s\n",
		BDirectWindow::SupportsWindowMode() ? "yes" : "no");

	sem_id started = create_sem(0, "a4_direct started");
	if (started < 0) {
		fprintf(stderr, "create_sem: %s\n", strerror(started));
		return 1;
	}

	ProbeWindow* window = new ProbeWindow(started);
	window->Show();

	bool granted = acquire_sem_etc(started, 1, B_RELATIVE_TIMEOUT, kWait)
		== B_OK;
	if (!granted) {
		printf("no B_DIRECT_START within %" B_PRIdBIGTIME " s\n",
			kWait / 1000000);
	}

	if (window->Lock())
		window->Quit();
	delete_sem(started);

	printf("direct mode %s: %s\n", granted ? "granted" : "refused",
		granted == expectGranted ? "PASS" : "FAIL");
	return granted == expectGranted ? 0 : 1;
}
