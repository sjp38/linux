// SPDX-License-Identifier: GPL-2.0
/*
 * Artificial memory access program for testing DAMON.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <time.h>

int main(int argc, char *argv[])
{
	char **regions;
	clock_t start_clock;
	int nr_regions;
	int sz_region;
	int access_time_ms;
	bool do_repeat = false;

	int i, j;

	if (argc < 4) {
		printf("Usage: %s <number> <size (bytes)> <time (ms)> [mode]\n",
				argv[0]);
		return -1;
	}

	nr_regions = atoi(argv[1]);
	sz_region = atoi(argv[2]);
	access_time_ms = atoi(argv[3]);

	if (argc > 4 && !strcmp(argv[4], "repeat"))
		do_repeat = true;

	if (prctl(PR_SET_THP_DISABLE, 1, 0, 0, 0)) {
		printf("prctl(PR_SET_THP_DISABLE) failed.\n");
		return -1;
	}

	regions = malloc(sizeof(*regions) * nr_regions);
	if (!regions) {
		printf("regions alloc fail\n");
		return -1;
	}
	for (i = 0; i < nr_regions; i++) {
		regions[i] = malloc(sz_region);
		if (!regions[i]) {
			printf("region %d alloc fail\n", i);
			for (j = 0; j < i; j++)
				free(regions[j]);
			free(regions);
			return -1;
		}
	}

	do {
		for (i = 0; i < nr_regions; i++) {
			start_clock = clock();
			while ((clock() - start_clock) * 1000 / CLOCKS_PER_SEC
					< access_time_ms)
				memset(regions[i], i, sz_region);
		}
	} while (do_repeat);

	for (i = 0; i < nr_regions; i++)
		free(regions[i]);
	free(regions);

	return 0;
}
