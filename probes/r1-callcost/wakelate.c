/*
 * Copyright 2026, rations.
 * Distributed under the terms of the MIT License.
 * SPDX-License-Identifier: MIT
 *
 * RenkuOS and Linux, no GPU: how long a sleeping thread takes to run after
 * another wakes it, by how long it had slept. A core that has been idle
 * longer sleeps deeper and takes longer to come back, so a test that wakes
 * at once (semcost) doesn't show what a game's worker threads get.
 *
 *   wakelate [wakes for each row, 300] [threads beside it, 0]
 *            [percent of a core each of them uses, 30]
 *
 * The threads beside it work about 0.3 ms at a time and sleep between, as a
 * game's workers do. With 30 of them at 10 percent only 3 cores' worth of
 * work is there: on a larger processor there is nearly always an idle core
 * for the woken thread, but more threads than cores to have run on.
 */

#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define MOST 10000
#define MOST_BESIDE 64

static sem_t sGo, sDone;
static volatile double sWoken;
static volatile int sQuit, sStopBeside;
static int sPercent = 30;


static double
now_us(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e6 + t.tv_nsec / 1e3;
}


static void *
sleeper(void *unused)
{
	(void)unused;
	for (;;) {
		while (sem_wait(&sGo) != 0)
			;
		sWoken = now_us();
		if (sQuit)
			return NULL;
		sem_post(&sDone);
	}
}


static void *
beside(void *seed)
{
	unsigned r = (unsigned)(size_t)seed * 7919 + 1;

	while (!sStopBeside) {
		double start = now_us();
		struct timespec t = { 0, 0 };
		r = r * 1103515245 + 12345;
		while (now_us() - start < 200 + (r >> 16) % 200)
			;
		r = r * 1103515245 + 12345;
		t.tv_nsec = (100 - sPercent) * 1000L * (200 + (r >> 16) % 200)
			/ sPercent;
		nanosleep(&t, NULL);
	}
	return NULL;
}


static int
compare(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return x < y ? -1 : x > y;
}


int
main(int argc, char **argv)
{
	static const int kGaps[] = { 20, 100, 500, 2000, 8000 };
	static double late[MOST];
	int count = argc > 1 ? atoi(argv[1]) : 300;
	int besides = argc > 2 ? atoi(argv[2]) : 0;
	pthread_t thread, others[MOST_BESIDE];
	size_t g;
	int i;

	if (argc > 3)
		sPercent = atoi(argv[3]);
	if (count < 10 || count > MOST || besides < 0 || besides > MOST_BESIDE
		|| sPercent < 1 || sPercent > 100) {
		fprintf(stderr, "usage: wakelate [10 to %d wakes] [0 to %d threads "
			"beside] [1 to 100 percent]\n", MOST, MOST_BESIDE);
		return 2;
	}
	sem_init(&sGo, 0, 0);
	sem_init(&sDone, 0, 0);
	if (pthread_create(&thread, NULL, sleeper, NULL) != 0)
		return 1;
	for (i = 0; i < besides; i++) {
		if (pthread_create(&others[i], NULL, beside, (void *)(size_t)i) != 0)
			return 1;
	}

	printf("slept for    median     90%%      99%%   longest  (us)\n");
	for (g = 0; g < sizeof(kGaps) / sizeof(kGaps[0]); g++) {
		for (i = 0; i < count; i++) {
			double start = now_us(), posted;
			/* the waker stays awake, so only the sleeper's core rests */
			while (now_us() - start < kGaps[g])
				;
			posted = now_us();
			sem_post(&sGo);
			while (sem_wait(&sDone) != 0)
				;
			late[i] = sWoken - posted;
		}
		qsort(late, count, sizeof(late[0]), compare);
		printf("%6d us  %8.1f %8.1f %8.1f %8.1f\n", kGaps[g],
			late[count / 2], late[count * 9 / 10], late[count * 99 / 100],
			late[count - 1]);
	}
	sStopBeside = 1;
	for (i = 0; i < besides; i++)
		pthread_join(others[i], NULL);
	sQuit = 1;
	sem_post(&sGo);
	pthread_join(thread, NULL);
	return 0;
}
