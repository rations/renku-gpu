/*
 * bfslog: how full a BFS volume's journal is, and how long small file
 * operations wait while it fills.
 *
 *	bfslog <raw partition> <seconds> [<directory> <files per second> [empty]]
 *
 * It only reads the partition (the superblock, 512 bytes in), 20 times a
 * second. With a directory it also makes small files there the way Mesa's
 * shader cache does (a temporary file, written and renamed, in one of 256
 * folders), from 4 threads, and reports each one that took over 0.5 s.
 * It removes its files at the end, outside the measured time, and the folders
 * too unless <directory> was there before. With "empty" the files have no
 * contents, so that only the journal and the blocks it covers are written.
 *
 * Fields: renkuos-source/src/add-ons/kernel/file_systems/bfs/bfs.h:59-81.
 * Copyright 2026, Distributed under the terms of the MIT License.
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define THREADS 4
static const char* sDir;
static double sEnd, sStart;
static int sRate, sEmpty, sMade[THREADS], sSlow[THREADS], sSlowish[THREADS];
static double sWorst[THREADS];

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static void name(char* out, size_t size, int thread, int i)
{
	snprintf(out, size, "%s/%02x/%d-%06d", sDir, (i * 37 + thread * 61) & 255,
		thread, i);
}

static void* maker(void* cookie)
{
	int thread = (int)(intptr_t)cookie, i;
	char path[512], temp[520], data[2000];
	memset(data, 'x', sizeof(data));
	for (i = 0; now() < sEnd; i++) {
		double start = now(), took;
		name(path, sizeof(path), thread, i);
		snprintf(temp, sizeof(temp), "%s.tmp", path);
		int fd = open(temp, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
		if (fd < 0 || write(fd, data, sEmpty ? 0 : 141 + (i * 331) % 1800) < 0) {
			perror(temp);
			break;
		}
		rename(temp, path);
		close(fd);
		sMade[thread]++;
		took = now() - start;
		if (took > sWorst[thread])
			sWorst[thread] = took;
		if (took > 0.1)
			sSlowish[thread]++;
		if (took > 0.5) {
			sSlow[thread]++;
			printf("%6.2f file waited %.2f s\n", now() - sStart, took);
		}
		if (took < (double)THREADS / sRate)
			usleep((useconds_t)(((double)THREADS / sRate - took) * 1e6));
	}
	return NULL;
}

int main(int argc, char** argv)
{
	uint8_t block[2048] __attribute__((aligned(4096)));
	pthread_t threads[THREADS];
	int i, fd, last = -1, size, peak = 0, keep = 0;
	double lastPrint = 0;
	if (argc < 3) {
		fprintf(stderr, "usage: bfslog <raw partition> <seconds> [<directory> "
			"<files per second> [empty]]\n");
		return 2;
	}
	fd = open(argv[1], O_RDONLY);
	if (fd < 0 || pread(fd, block, 2048, 0) != 2048
		|| *(uint32_t*)(block + 512 + 32) != 0x42465331) {
		fprintf(stderr, "%s: not a BFS partition, or not readable\n", argv[1]);
		return 1;
	}
	size = *(uint16_t*)(block + 512 + 88 + 6);
	printf("journal: %d blocks of %u bytes\n", size,
		*(uint32_t*)(block + 512 + 40));
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (argc > 4) {
		char path[512];
		sDir = argv[3];
		sRate = atoi(argv[4]);
		sEmpty = argc > 5;
		keep = mkdir(sDir, 0755) != 0 && errno == EEXIST;
		for (i = 0; i < 256; i++) {
			snprintf(path, sizeof(path), "%s/%02x", sDir, i);
			mkdir(path, 0755);
		}
	}
	sStart = now();
	sEnd = sStart + atof(argv[2]);
	if (sDir != NULL) {
		for (i = 0; i < THREADS; i++)
			pthread_create(&threads[i], NULL, maker, (void*)(intptr_t)i);
	}
	while (now() < sEnd) {
		double before = now();
		if (pread(fd, block, 2048, 0) != 2048)
			break;
		int64_t start = *(int64_t*)(block + 512 + 96);
		int64_t end = *(int64_t*)(block + 512 + 104);
		int used = (int)(start <= end ? end - start : size - start + end);
		if (used > peak)
			peak = used;
		if (used != last && (abs(used - last) > size / 16
				|| before - lastPrint > 1)) {
			printf("%6.2f journal %4d of %d (%d%%)\n", before - sStart, used,
				size, used * 100 / size);
			last = used;
			lastPrint = before;
		}
		if (now() - before > 0.5)
			printf("%6.2f a raw read took %.2f s\n", now() - sStart,
				now() - before);
		usleep(50000);
	}
	if (sDir != NULL) {
		int made = 0, slow = 0, slowish = 0, t;
		double worst = 0;
		char path[512];
		for (t = 0; t < THREADS; t++) {
			pthread_join(threads[t], NULL);
			made += sMade[t];
			slow += sSlow[t];
			slowish += sSlowish[t];
			if (sWorst[t] > worst)
				worst = sWorst[t];
		}
		printf("%d files in %.1f s; %d waited over 0.1 s, %d over 0.5 s, "
			"longest %.2f s; journal at most %d%% full\n", made,
			now() - sStart, slowish, slow, worst, peak * 100 / size);
		for (t = 0; t < THREADS; t++) {
			for (i = 0; i < sMade[t]; i++) {
				name(path, sizeof(path), t, i);
				unlink(path);
			}
		}
		for (i = 0; i < 256 && !keep; i++) {
			snprintf(path, sizeof(path), "%s/%02x", sDir, i);
			rmdir(path);
		}
		if (!keep)
			rmdir(sDir);
		printf("cleaned up after %.1f s\n", now() - sStart);
	}
	return 0;
}
