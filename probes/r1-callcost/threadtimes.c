/*
 * Copyright 2026, rations.
 * Distributed under the terms of the MIT License.
 * SPDX-License-Identifier: MIT
 *
 * RenkuOS only: how busy each thread of a program is, in user code and in the
 * kernel, over some seconds. It reads get_thread_info, as top does; it never
 * stops or traces a thread.
 *
 *   threadtimes <team id | part of its command line> [seconds] [lines]
 */
#include <OS.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_THREADS 512

struct sample {
	thread_id id;
	char name[B_OS_NAME_LENGTH];
	bigtime_t user, kernel;
};

static int
take(team_id team, struct sample *s)
{
	thread_info info;
	int32 cookie = 0;
	int n = 0;

	while (n < MAX_THREADS && get_next_thread_info(team, &cookie, &info) == B_OK) {
		s[n].id = info.thread;
		strlcpy(s[n].name, info.name, sizeof(s[n].name));
		s[n].user = info.user_time;
		s[n++].kernel = info.kernel_time;
	}
	return n;
}

static int
busier(const void *a, const void *b)
{
	const struct sample *x = a, *y = b;
	bigtime_t p = x->user + x->kernel, q = y->user + y->kernel;

	return p < q ? 1 : p > q ? -1 : 0;
}

int
main(int argc, char **argv)
{
	static struct sample before[MAX_THREADS], after[MAX_THREADS];
	double seconds = argc > 2 ? atof(argv[2]) : 3;
	int lines = argc > 3 ? atoi(argv[3]) : 12;
	team_id team = -1;
	int32 most = 0;
	team_info info;
	int32 cookie = 0;

	if (argc < 2 || seconds <= 0) {
		fprintf(stderr, "usage: threadtimes <team id | name part> [seconds] "
			"[lines]\n");
		return 2;
	}
	while (get_next_team_info(&cookie, &info) == B_OK) {
		if (info.team != getpid() && (info.team == atoi(argv[1])
				|| strstr(info.args, argv[1]) != NULL)
				&& info.thread_count > most) {
			/* the one with the most threads, not a launcher's */
			team = info.team;
			most = info.thread_count;
		}
	}
	if (team < 0) {
		fprintf(stderr, "no team matches %s\n", argv[1]);
		return 1;
	}

	int n = take(team, before);
	bigtime_t start = system_time();
	snooze((bigtime_t)(seconds * 1e6));
	int m = take(team, after);
	double wall = system_time() - start;

	for (int i = 0; i < m; i++) {
		for (int j = 0; j < n; j++) {
			if (before[j].id == after[i].id) {
				after[i].user -= before[j].user;
				after[i].kernel -= before[j].kernel;
				break;
			}
		}
	}
	qsort(after, m, sizeof(after[0]), busier);
	printf("team %d, %d threads, %.1f s: percent of one core\n", (int)team, m,
		wall / 1e6);
	double user = 0, kernel = 0;
	for (int i = 0; i < m; i++) {
		user += after[i].user;
		kernel += after[i].kernel;
		if (i < lines)
			printf("%7d  user %5.1f  kernel %5.1f  %s\n", (int)after[i].id,
				100 * after[i].user / wall, 100 * after[i].kernel / wall,
				after[i].name);
	}
	printf("    all  user %5.1f  kernel %5.1f\n", 100 * user / wall,
		100 * kernel / wall);
	return 0;
}
