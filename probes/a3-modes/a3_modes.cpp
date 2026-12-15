/*
 * Copyright 2026, rations.
 * Distributed under the terms of the MIT License.
 * SPDX-License-Identifier: MIT
 *
 * a3_modes: lists the screen's modes, or shows each one in turn for the
 * person at the screen to answer (A3 note 3). It uses only BScreen's public
 * calls, as Screen preferences does, and never stores a mode: SetMode() with
 * makeDefault false.
 *
 *   a3_modes list
 *   a3_modes cycle [seconds] [first [last]]
 */

#include <Application.h>
#include <Font.h>
#include <Screen.h>
#include <String.h>
#include <View.h>
#include <Window.h>

#include <OS.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>


static const uint32 kMsgLabel = 'labl';
static const uint32 kMsgAnswer = 'answ';

enum answer {
	ANSWER_NONE,
	ANSWER_RIGHT,
	ANSWER_WRONG,
	ANSWER_STOP
};


static double
refresh_rate(const display_mode& mode)
{
	const display_timing& t = mode.timing;
	if (t.h_total == 0 || t.v_total == 0)
		return 0;
	return t.pixel_clock * 1000.0 / ((double)t.h_total * t.v_total);
}


/*!	A mode that looks scaled: the totals, sync and clock of a taller mode.
	The accelerant's scaled modes are the native timing with a smaller size
	(kms.cpp, build_mode_list). Wider modes of one height can share a timing,
	as 3840x2160 and 4096x2160 do at 24 Hz, so a narrower mode alone isn't
	taken as scaled. This is the probe's reading, not the accelerant's. */
static bool
looks_scaled(const display_mode* modes, uint32 count, uint32 index)
{
	const display_timing& a = modes[index].timing;
	for (uint32 i = 0; i < count; i++) {
		const display_timing& b = modes[i].timing;
		if (i != index && a.pixel_clock == b.pixel_clock
			&& a.h_total == b.h_total && a.v_total == b.v_total
			&& a.h_sync_start == b.h_sync_start
			&& a.v_sync_start == b.v_sync_start && a.flags == b.flags
			&& modes[i].space == modes[index].space
			&& a.v_display < b.v_display)
			return true;
	}
	return false;
}


static bool
same_mode(const display_mode& a, const display_mode& b)
{
	return memcmp(&a.timing, &b.timing, sizeof(a.timing)) == 0
		&& a.virtual_width == b.virtual_width && a.space == b.space;
}


static void
describe(const display_mode* modes, uint32 count, uint32 index, BString& out)
{
	const display_mode& mode = modes[index];
	out.SetToFormat("%" B_PRIu32 "/%" B_PRIu32 "  %u x %u  %.2f Hz",
		index + 1, count, mode.timing.h_display, mode.timing.v_display,
		refresh_rate(mode));
	switch (mode.space) {
		case B_RGB32:
			break;
		case B_RGB24:
			out << "  24-bit";
			break;
		case B_RGB16:
			out << "  16-bit";
			break;
		case B_RGB15:
			out << "  15-bit";
			break;
		case B_CMAP8:
			out << "  8-bit";
			break;
		default:
			out << "  space " << (uint32)mode.space;
			break;
	}
	if (looks_scaled(modes, count, index))
		out << "  scaled";
}


class FrameView : public BView {
public:
	FrameView(BRect frame, sem_id answered, int32* answer)
		:
		BView(frame, "frame", B_FOLLOW_ALL, B_WILL_DRAW | B_FRAME_EVENTS),
		fAnswered(answered),
		fAnswer(answer)
	{
		SetViewColor(0, 0, 0);
	}

	void SetLabel(const char* label)
	{
		fLabel = label;
		Invalidate();
	}

	virtual void Draw(BRect)
	{
		BRect b = Bounds();
		// The outermost pixels, in two colours, so a missing edge shows.
		SetHighColor(0, 255, 0);
		for (int i = 0; i < 4; i++)
			StrokeRect(b.InsetByCopy(i, i));
		SetHighColor(255, 0, 0);
		float mark = b.Height() / 12;
		FillRect(BRect(b.left, b.top, b.left + mark, b.top + mark));
		FillRect(BRect(b.right - mark, b.top, b.right, b.top + mark));
		FillRect(BRect(b.left, b.bottom - mark, b.left + mark, b.bottom));
		FillRect(BRect(b.right - mark, b.bottom - mark, b.right, b.bottom));

		BFont font(be_bold_font);
		font.SetSize(b.Height() / 14);
		SetFont(&font);
		SetHighColor(255, 255, 255);
		float width = StringWidth(fLabel.String());
		DrawString(fLabel.String(),
			BPoint((b.Width() - width) / 2, b.Height() / 2));

		font.SetSize(b.Height() / 36);
		SetFont(&font);
		const char* help
			= "Space: right    B: wrong    Escape: stop and go back";
		width = StringWidth(help);
		DrawString(help, BPoint((b.Width() - width) / 2,
			b.Height() / 2 + b.Height() / 10));
	}

	virtual void KeyDown(const char* bytes, int32 numBytes)
	{
		int32 answer = ANSWER_NONE;
		switch (bytes[0]) {
			case B_SPACE:
			case B_ENTER:
				answer = ANSWER_RIGHT;
				break;
			case 'b':
			case 'B':
				answer = ANSWER_WRONG;
				break;
			case B_ESCAPE:
				answer = ANSWER_STOP;
				break;
			default:
				BView::KeyDown(bytes, numBytes);
				return;
		}
		// Only the first answer to a mode counts.
		if (atomic_test_and_set(fAnswer, answer, ANSWER_NONE) == ANSWER_NONE)
			release_sem(fAnswered);
	}

private:
	BString		fLabel;
	sem_id		fAnswered;
	int32*		fAnswer;
};


class FrameWindow : public BWindow {
public:
	FrameWindow(BRect frame, sem_id answered, int32* answer)
		:
		BWindow(frame, "a3_modes", B_NO_BORDER_WINDOW_LOOK,
			B_NORMAL_WINDOW_FEEL,
			B_NOT_MOVABLE | B_NOT_RESIZABLE | B_NOT_ZOOMABLE
				| B_NOT_MINIMIZABLE | B_ASYNCHRONOUS_CONTROLS,
			B_ALL_WORKSPACES)
	{
		fView = new FrameView(Bounds(), answered, answer);
		AddChild(fView);
		fView->MakeFocus();
	}

	virtual void ScreenChanged(BRect frame, color_space)
	{
		MoveTo(frame.LeftTop());
		ResizeTo(frame.Width(), frame.Height());
		fView->Invalidate();
		Activate();
	}

	virtual void MessageReceived(BMessage* message)
	{
		if (message->what == kMsgLabel) {
			fView->SetLabel(message->GetString("label", ""));
			return;
		}
		BWindow::MessageReceived(message);
	}

private:
	FrameView*	fView;
};


struct cycle_args {
	display_mode*	modes;
	uint32			count;
	uint32			first;
	uint32			last;
	bigtime_t		timeout;
	display_mode	original;
	FrameWindow*	window;
	sem_id			answered;
	int32			answer;
	int				result;
};


static void
set_label(FrameWindow* window, const char* label)
{
	BMessage message(kMsgLabel);
	message.AddString("label", label);
	window->PostMessage(&message);
}


static int32
cycle_thread(void* data)
{
	cycle_args& args = *(cycle_args*)data;
	BScreen screen(B_MAIN_SCREEN_ID);
	uint32 right = 0, wrong = 0, silent = 0, failed = 0;
	bool stopped = false;

	for (uint32 i = args.first; i <= args.last && !stopped; i++) {
		BString label;
		describe(args.modes, args.count, i, label);
		set_label(args.window, label.String());

		// Any key pressed before this mode was shown doesn't count.
		atomic_set(&args.answer, ANSWER_NONE);
		while (acquire_sem_etc(args.answered, 1, B_RELATIVE_TIMEOUT, 0)
				== B_OK) {
		}

		bigtime_t start = system_time();
		status_t status = screen.SetMode(&args.modes[i], false);
		bigtime_t took = system_time() - start;
		display_mode now;
		bool matches = screen.GetMode(&now) == B_OK
			&& memcmp(&now.timing, &args.modes[i].timing,
				sizeof(now.timing)) == 0;
		printf("mode %s: set %s in %" B_PRIdBIGTIME " ms, %s\n",
			label.String(), status == B_OK ? "ok" : strerror(status),
			took / 1000, matches ? "now the screen's mode" : "NOT the screen's mode");
		if (status != B_OK || !matches) {
			failed++;
			continue;
		}

		status_t waited = acquire_sem_etc(args.answered, 1, B_RELATIVE_TIMEOUT,
			args.timeout);
		int32 answer = waited == B_OK ? atomic_get(&args.answer) : ANSWER_NONE;
		switch (answer) {
			case ANSWER_RIGHT:
				printf("  person: right\n");
				right++;
				break;
			case ANSWER_WRONG:
				printf("  person: WRONG\n");
				wrong++;
				break;
			case ANSWER_STOP:
				printf("  person: stop\n");
				stopped = true;
				break;
			default:
				printf("  no answer in %" B_PRIdBIGTIME " s\n",
					args.timeout / 1000000);
				silent++;
				break;
		}
	}

	set_label(args.window, "going back");
	status_t status = screen.SetMode(&args.original, false);
	display_mode now;
	bool back = screen.GetMode(&now) == B_OK && same_mode(now, args.original);
	printf("back to %u x %u %.2f Hz: %s, %s\n", args.original.timing.h_display,
		args.original.timing.v_display, refresh_rate(args.original),
		status == B_OK ? "ok" : strerror(status),
		back ? "now the screen's mode" : "NOT the screen's mode");
	printf("right %" B_PRIu32 ", wrong %" B_PRIu32 ", no answer %" B_PRIu32
		", failed to set %" B_PRIu32 "%s\n", right, wrong, silent, failed,
		stopped ? ", stopped by the person" : "");

	args.result = wrong == 0 && silent == 0 && failed == 0 && back && !stopped
		? 0 : 1;
	be_app->PostMessage(B_QUIT_REQUESTED);
	return 0;
}


static int
usage(void)
{
	fprintf(stderr, "usage: a3_modes list\n"
		"       a3_modes cycle [seconds] [first [last]]\n");
	return 2;
}


int
main(int argc, char** argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (argc < 2)
		return usage();
	bool list = strcmp(argv[1], "list") == 0;
	if (!list && strcmp(argv[1], "cycle") != 0)
		return usage();

	BApplication app("application/x-vnd.renku-gpu-a3-modes");
	BScreen screen(B_MAIN_SCREEN_ID);
	if (!screen.IsValid()) {
		fprintf(stderr, "a3_modes: no screen\n");
		return 1;
	}

	display_mode* modes = NULL;
	uint32 count = 0;
	display_mode original;
	if (screen.GetModeList(&modes, &count) != B_OK || count == 0
		|| screen.GetMode(&original) != B_OK) {
		fprintf(stderr, "a3_modes: no mode list\n");
		return 1;
	}

	if (list) {
		for (uint32 i = 0; i < count; i++) {
			BString label;
			describe(modes, count, i, label);
			printf("%s  clock %" B_PRIu32 " kHz%s\n", label.String(),
				modes[i].timing.pixel_clock,
				memcmp(&modes[i].timing, &original.timing,
					sizeof(original.timing)) == 0 ? "  (current)" : "");
		}
		free(modes);
		return 0;
	}

	cycle_args args;
	memset(&args, 0, sizeof(args));
	args.modes = modes;
	args.count = count;
	args.original = original;
	args.timeout = 20 * 1000000LL;
	args.first = 0;
	args.last = count - 1;
	if (argc > 2) {
		long seconds = strtol(argv[2], NULL, 10);
		if (seconds < 1 || seconds > 600)
			return usage();
		args.timeout = seconds * 1000000LL;
	}
	if (argc > 3) {
		long first = strtol(argv[3], NULL, 10);
		long last = argc > 4 ? strtol(argv[4], NULL, 10) : first;
		if (first < 1 || last < first || (unsigned long)last > count)
			return usage();
		args.first = first - 1;
		args.last = last - 1;
	}

	args.answered = create_sem(0, "a3_modes answered");
	if (args.answered < 0)
		return 1;
	args.window = new FrameWindow(screen.Frame(), args.answered, &args.answer);
	args.window->Show();
	args.window->Activate();

	args.result = 1;
	thread_id thread = spawn_thread(cycle_thread, "a3_modes cycle",
		B_NORMAL_PRIORITY, &args);
	if (thread < 0 || resume_thread(thread) != B_OK) {
		fprintf(stderr, "a3_modes: no thread\n");
		return 1;
	}
	app.Run();
	status_t exitValue;
	wait_for_thread(thread, &exitValue);
	delete_sem(args.answered);
	free(modes);
	return args.result;
}
