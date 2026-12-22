/*
 * Copyright 2026, rations.
 * Distributed under the terms of the MIT License.
 * SPDX-License-Identifier: MIT
 *
 * RenkuOS only, no GPU: whether busy threads of a lower priority still run
 * beside pairs of threads that hand a turn to and fro without a pause, so
 * that each sleeps very often and very briefly. The check that a scheduler
 * change which helps the pairs doesn't starve the rest.
 *
 *   starvecost [pairs, default 2 per CPU] [busy threads, default 1 per CPU]
 *              [seconds, default 6]
 */
#include <OS.h>
#include <stdio.h>
#include <stdlib.h>

#define MAX_THREADS 256

struct pair {
	sem_id sems[2];
	int64 turns;
};

struct busy {
	bigtime_t longest;	/* the longest time it didn't run */
	bigtime_t ran;		/* CPU time */
};

static volatile int stop;
static struct pair pairs[MAX_THREADS];
static struct busy busies[MAX_THREADS];

static int32
first(void *arg)
{
	struct pair *p = arg;

	while (!stop) {
		release_sem(p->sems[0]);
		acquire_sem(p->sems[1]);
		p->turns++;
	}
	delete_sem(p->sems[0]);
	return 0;
}

static int32
second(void *arg)
{
	struct pair *p = arg;

	while (acquire_sem(p->sems[0]) == B_OK)
		release_sem(p->sems[1]);
	return 0;
}

static int32
spin(void *arg)
{
	struct busy *b = arg;
	bigtime_t last = system_time(), now;
	thread_info info;

	while (!stop) {
		now = system_time();
		if (now - last > b->longest)
			b->longest = now - last;
		last = now;
	}
	/* one that never ran again before the end */
	get_thread_info(find_thread(NULL), &info);
	b->ran = info.user_time + info.kernel_time;
	return 0;
}

int
main(int argc, char **argv)
{
	system_info info;
	thread_id threads[3 * MAX_THREADS];
	int count = 0;
	status_t status;

	get_system_info(&info);
	int pair_count = argc > 1 ? atoi(argv[1]) : 2 * (int)info.cpu_count;
	int busy_count = argc > 2 ? atoi(argv[2]) : (int)info.cpu_count;
	int seconds = argc > 3 ? atoi(argv[3]) : 6;
	if (pair_count < 0 || pair_count > MAX_THREADS || busy_count < 1
		|| busy_count > MAX_THREADS || seconds < 1 || seconds > 60)
		return 2;

	/* above the rest, so that it can end the run */
	set_thread_priority(find_thread(NULL), B_FIRST_REAL_TIME_PRIORITY);
	for (int i = 0; i < busy_count; i++) {
		threads[count++] = spawn_thread(spin, "busy", B_LOW_PRIORITY,
			&busies[i]);
	}
	for (int i = 0; i < pair_count; i++) {
		pairs[i].sems[0] = create_sem(0, "there");
		pairs[i].sems[1] = create_sem(0, "back");
		threads[count++] = spawn_thread(second, "second",
			B_NORMAL_PRIORITY, &pairs[i]);
		threads[count++] = spawn_thread(first, "first",
			B_NORMAL_PRIORITY, &pairs[i]);
	}
	for (int i = 0; i < count; i++)
		resume_thread(threads[i]);
	snooze(seconds * 1000000LL);
	stop = 1;
	for (int i = 0; i < count; i++)
		wait_for_thread(threads[i], &status);

	int64 turns = 0;
	bigtime_t ran = 0, least = -1, longest = 0;
	for (int i = 0; i < pair_count; i++)
		turns += pairs[i].turns;
	for (int i = 0; i < busy_count; i++) {
		ran += busies[i].ran;
		if (least < 0 || busies[i].ran < least)
			least = busies[i].ran;
		if (busies[i].longest > longest)
			longest = busies[i].longest;
	}
	printf("%d pairs, %d busy threads below them, %d s: %.0f turns/ms; "
		"the busy threads had %.2f CPUs together, the least %.1f%% of one, "
		"the longest wait %.1f ms\n", pair_count, busy_count, seconds,
		turns / 1000. / seconds, ran / 1e6 / seconds,
		least / 1e4 / seconds, longest / 1000.);
	return 0;
}
