/*
 * Copyright 2026, rations.
 * Distributed under the terms of the MIT License.
 * SPDX-License-Identifier: MIT
 *
 * RenkuOS and Linux, no GPU: the clock a processor core really runs at. It
 * times a chain of multiplications that each need the one before; one takes
 * 3 cycles on every x86-64 core from Zen and Skylake on, whatever the clock.
 *
 *   cpuclock           one thread: steady for a second, then in short bursts
 *                      with sleeps between, as a game's threads work
 *   cpuclock <threads> the same with that many threads at once
 */

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define MAX_THREADS 64

static pthread_barrier_t sStart;


static double
now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}


/* 10 * rounds multiplications in a chain; returns the seconds they took */
static double
chain(long rounds)
{
	unsigned long x = 3;
	double start = now();

	__asm__ volatile(
		"1:\n"
		"imul %0, %0\n imul %0, %0\n imul %0, %0\n imul %0, %0\n imul %0, %0\n"
		"imul %0, %0\n imul %0, %0\n imul %0, %0\n imul %0, %0\n imul %0, %0\n"
		"dec %1\n"
		"jnz 1b\n"
		: "+r" (x), "+r" (rounds) : : "cc");
	return now() - start;
}


/* GHz over about `total` seconds of work, in bursts with sleeps between */
static double
clock_of(long rounds, long sleepUs, double total)
{
	double worked = 0;
	double cycles = 0;

	while (worked < total) {
		if (sleepUs > 0) {
			struct timespec t = { 0, sleepUs * 1000 };
			nanosleep(&t, NULL);
		}
		worked += chain(rounds);
		cycles += rounds * 30.0;
	}
	return cycles / worked / 1e9;
}


static void *
worker(void *result)
{
	double *ghz = result;

	pthread_barrier_wait(&sStart);
	ghz[0] = clock_of(10000000, 0, 1.0);
	pthread_barrier_wait(&sStart);
	ghz[1] = clock_of(100000, 1000, 0.3);	/* bursts of about 0.7 ms */
	pthread_barrier_wait(&sStart);
	ghz[2] = clock_of(10000, 1000, 0.05);	/* bursts of about 70 us */
	return NULL;
}


int
main(int argc, char **argv)
{
	static const char *const kNames[] = { "steady", "bursts of 0.7 ms",
		"bursts of 70 us" };
	int count = argc > 1 ? atoi(argv[1]) : 1;
	pthread_t threads[MAX_THREADS];
	double ghz[MAX_THREADS][3];
	int i, j;

	if (count < 1 || count > MAX_THREADS) {
		fprintf(stderr, "usage: cpuclock [1 to %d threads]\n", MAX_THREADS);
		return 2;
	}
	pthread_barrier_init(&sStart, NULL, count);
	for (i = 0; i < count; i++) {
		if (pthread_create(&threads[i], NULL, worker, ghz[i]) != 0) {
			fprintf(stderr, "can't start thread %d\n", i);
			return 1;
		}
	}
	for (i = 0; i < count; i++)
		pthread_join(threads[i], NULL);

	for (j = 0; j < 3; j++) {
		double low = ghz[0][j], high = ghz[0][j], sum = 0;
		for (i = 0; i < count; i++) {
			sum += ghz[i][j];
			if (ghz[i][j] < low)
				low = ghz[i][j];
			if (ghz[i][j] > high)
				high = ghz[i][j];
		}
		printf("%-18s %5.2f GHz  (%.2f to %.2f)\n", kNames[j], sum / count,
			low, high);
	}
	return 0;
}
