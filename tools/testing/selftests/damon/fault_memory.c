// SPDX-License-Identifier: GPL-2.0
/*
 * Allocate and fault memory as requested.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char *argv[])
{
	int sz_memory;
	void *memory;

	if (argc < 2) {
		printf("Usage: %s <size (bytes)>\n", argv[0]);
		return -1;
	}

	sz_memory = atoi(argv[1]);
	if (sz_memory < 0) {
		printf("<0 size\n");
		return -1;
	}

	memory = malloc(sz_memory);
	if (!memory) {
		printf("memory alloc fail\n");
		return -1;
	}

	memset(memory, 1, sz_memory);
	printf("%d bytes of memory is allocated and faulted at %p\n",
			sz_memory, memory);
	printf("enter anything to finish this program\n");
	getchar();
	free(memory);
	return 0;
}
