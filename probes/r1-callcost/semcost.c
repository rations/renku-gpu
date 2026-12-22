/*
 * Copyright 2026, rations.
 * Distributed under the terms of the MIT License.
 * SPDX-License-Identifier: MIT
 *
 * RenkuOS only, no GPU: how long two threads take to hand a turn to and fro
 * with semaphores while other threads keep every CPU busy. The control for
 * callcost's "submit and wait": what the scheduler alone does.
 *
 *   semcost [busy threads, default 16] [rounds, default 500]
 */
#include <OS.h>
#include <stdio.h>
#include <stdlib.h>

#define SLOW	1000	/* us: a wait for a time slice, not for a wake */
#define MAX_GAP	64

static sem_id sems[2];
static int rounds = 500;
static volatile int stop;

static bigtime_t *took;

static int
smaller(const void *a, const void *b)
{
	bigtime_t x = *(const bigtime_t *)a, y = *(const bigtime_t *)b;

	return x < y ? -1 : x > y;
}

static int32
spin(void *arg)
{
	volatile unsigned n = 0;

	(void)arg;
	while (!stop)
		n++;
	return 0;
}

static int32
answer(void *arg)
{
	(void)arg;
	for (int i = 0; i < rounds; i++) {
		acquire_sem(sems[0]);
		release_sem(sems[1]);
	}
	return 0;
}

static void
run(const char *what, int busy, int busy_priority, int priority)
{
	thread_id threads[64], other;
	status_t status;

	stop = 0;
	for (int i = 0; i < busy; i++) {
		threads[i] = spawn_thread(spin, "busy", busy_priority, NULL);
		resume_thread(threads[i]);
	}
	snooze(200000);
	set_thread_priority(find_thread(NULL), priority);
	other = spawn_thread(answer, "answer", priority, NULL);
	resume_thread(other);
	bigtime_t start = system_time(), last = start;
	for (int i = 0; i < rounds; i++) {
		release_sem(sems[0]);
		acquire_sem(sems[1]);
		bigtime_t t = system_time();
		took[i] = t - last;
		last = t;
	}
	bigtime_t end = last;
	stop = 1;
	wait_for_thread(other, &status);
	for (int i = 0; i < busy; i++)
		wait_for_thread(threads[i], &status);
	set_thread_priority(find_thread(NULL), B_NORMAL_PRIORITY);
	int slow = 0, previous = -1, gaps[MAX_GAP + 1] = { 0 };
	for (int i = 0; i < rounds; i++) {
		if (took[i] < SLOW)
			continue;
		if (previous >= 0)
			gaps[i - previous < MAX_GAP ? i - previous : MAX_GAP]++;
		previous = i;
		slow++;
	}
	qsort(took, rounds, sizeof(took[0]), smaller);
	printf("%-38s mean %7.1f us; half within %5d, 75%% %5d, 90%% %5d, most %5d\n",
		what, (double)(end - start) / rounds, (int)took[rounds / 2],
		(int)took[rounds * 3 / 4], (int)took[rounds * 9 / 10],
		(int)took[rounds - 1]);
	if (slow == 0)
		return;
	printf("    %d of %d took %d us or more; rounds from one to the next (times seen):",
		slow, rounds, SLOW);
	for (int i = 1; i <= MAX_GAP; i++) {
		if (gaps[i] > 0)
			printf(" %d%s (%d)", i, i == MAX_GAP ? "+" : "", gaps[i]);
	}
	printf("\n");
}

int
main(int argc, char **argv)
{
	int busy = argc > 1 ? atoi(argv[1]) : 16;

	if (argc > 2)
		rounds = atoi(argv[2]);
	if (busy < 0 || busy > 64 || rounds < 1)
		return 2;
	took = calloc(rounds, sizeof(took[0]));
	if (took == NULL)
		return 1;
	sems[0] = create_sem(0, "there");
	sems[1] = create_sem(0, "back");
	run("nothing beside it", 0, 0, B_NORMAL_PRIORITY);
	run("busy threads at the same priority", busy, B_NORMAL_PRIORITY,
		B_NORMAL_PRIORITY);
	run("busy threads below it", busy, B_LOW_PRIORITY, B_NORMAL_PRIORITY);
	run("the pair at urgent display priority", busy, B_NORMAL_PRIORITY,
		B_URGENT_DISPLAY_PRIORITY);
	run("the pair at real-time priority", busy, B_NORMAL_PRIORITY,
		B_FIRST_REAL_TIME_PRIORITY);
	return 0;
}
