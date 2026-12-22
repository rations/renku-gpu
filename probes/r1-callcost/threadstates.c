/*
 * Copyright 2026, rations.
 * Distributed under the terms of the MIT License.
 * SPDX-License-Identifier: MIT
 *
 * RenkuOS only: what some threads are doing, sampled about 1,000 times a
 * second: running, ready but without a CPU, or waiting, and on which
 * semaphore if it is one. It reads get_thread_info, as top does; it never
 * stops or traces a thread.
 *
 *   threadstates <seconds> <thread id>...
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <OS.h>

#define MAX_THREADS 16
#define MAX_NAMES 24

struct tally {
	thread_id	id;
	int			samples, running, ready, waiting, other;
	int			names;
	struct {
		char	name[B_OS_NAME_LENGTH];
		int		count;
	} on[MAX_NAMES];
};


static void
waiting_on(struct tally *t, sem_id sem)
{
	sem_info info;
	const char *name = "(not a semaphore)";
	int i;

	if (sem > 0)
		name = get_sem_info(sem, &info) == B_OK ? info.name : "(semaphore gone)";

	for (i = 0; i < t->names; i++) {
		if (strcmp(t->on[i].name, name) == 0)
			break;
	}
	if (i == t->names) {
		if (i == MAX_NAMES)
			return;
		strlcpy(t->on[i].name, name, sizeof(t->on[i].name));
		t->names++;
	}
	t->on[i].count++;
}


int
main(int argc, char **argv)
{
	static struct tally tallies[MAX_THREADS];
	int count = argc - 2, i, j;

	if (argc < 3 || count > MAX_THREADS || atof(argv[1]) <= 0) {
		fprintf(stderr, "usage: threadstates <seconds> <thread id>... "
			"(at most %d)\n", MAX_THREADS);
		return 2;
	}
	for (i = 0; i < count; i++)
		tallies[i].id = atoi(argv[i + 2]);

	bigtime_t end = system_time() + (bigtime_t)(atof(argv[1]) * 1e6);
	while (system_time() < end) {
		for (i = 0; i < count; i++) {
			struct tally *t = &tallies[i];
			thread_info info;
			if (get_thread_info(t->id, &info) != B_OK)
				continue;
			t->samples++;
			if (info.state == B_THREAD_RUNNING)
				t->running++;
			else if (info.state == B_THREAD_READY)
				t->ready++;
			else if (info.state == B_THREAD_WAITING
				|| info.state == B_THREAD_ASLEEP) {
				t->waiting++;
				waiting_on(t, info.sem);
			} else
				t->other++;
		}
		snooze(1000);
	}

	for (i = 0; i < count; i++) {
		struct tally *t = &tallies[i];
		if (t->samples == 0) {
			printf("%7d  no such thread\n", (int)t->id);
			continue;
		}
		double percent = 100.0 / t->samples;
		printf("%7d  %d samples: running %.1f%%, ready %.1f%%, waiting %.1f%%, "
			"other %.1f%%\n", (int)t->id, t->samples, t->running * percent,
			t->ready * percent, t->waiting * percent, t->other * percent);
		for (j = 0; j < t->names; j++) {
			printf("           %5.1f%%  %s\n", t->on[j].count * percent,
				t->on[j].name);
		}
	}
	return 0;
}
