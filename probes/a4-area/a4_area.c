/*
 * Copyright 2026, rations.
 * Distributed under the terms of the MIT License.
 * SPDX-License-Identifier: MIT
 *
 * A4 (docs/design/A4-direct-windows.md): the check app_server makes before it
 * offers direct mode, DirectWindowInfo::CanShare(), run on three kinds of area:
 * one the program made, a clone of it (as app_server's mapping of a frame
 * buffer is), and, where there is an amdgpu render node, a CPU mapping of a GPU
 * buffer, which the gpu module makes as a kernel area (as it does the KMS
 * accelerant's frame buffer). Each time it prints the answer, whether the
 * area's protection is the same afterwards, and what SetState()'s own call
 * returns.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <OS.h>

/* RenkuOS's headers/private/system/vm_defs.h, which app_server includes */
#define B_USER_PROTECTION \
	(B_READ_AREA | B_WRITE_AREA | B_EXECUTE_AREA | B_STACK_AREA)

#include <amdgpu.h>
#include <amdgpu_drm.h>
#include <xf86drm.h>

#include <fcntl.h>
#include <unistd.h>


static int sFailures;


/* The same steps as DirectWindowInfo::CanShare(), for a user address. */
static bool
can_share(void* bits)
{
	area_id area = area_for(bits);
	if (area < 0)
		return false;

	area_info info;
	if (get_area_info(area, &info) != B_OK)
		return false;

	return set_area_protection(area,
		info.protection & (B_USER_PROTECTION | B_CLONEABLE_AREA)) == B_OK;
}


static void
check(const char* what, void* bits, bool expected)
{
	area_id area = area_for(bits);
	area_info before, after;
	if (area < 0 || get_area_info(area, &before) != B_OK) {
		printf("FAIL %s: no area for %p\n", what, bits);
		sFailures++;
		return;
	}

	bool shared = can_share(bits);
	get_area_info(area, &after);
	bool same = before.protection == after.protection;

	printf("%s %s: CanShare %s (expected %s), protection %#" B_PRIx32
		" before, %#" B_PRIx32 " after\n",
		shared == expected && same ? "ok  " : "FAIL", what,
		shared ? "yes" : "no", expected ? "yes" : "no", before.protection,
		after.protection);
	if (shared != expected || !same)
		sFailures++;

	if (!expected) {
		/* SetState()'s call: refused as well, and nothing changed. */
		status_t status = set_area_protection(area,
			B_READ_AREA | B_WRITE_AREA | B_CLONEABLE_AREA);
		get_area_info(area, &after);
		bool refused = status != B_OK && after.protection == before.protection;
		printf("%s %s: SetState's set_area_protection: %s, protection %#"
			B_PRIx32 "\n", refused ? "ok  " : "FAIL", what, strerror(status),
			after.protection);
		if (!refused)
			sFailures++;
	}
}


static void
check_gpu_mapping(void)
{
	drmDevicePtr devices[16];
	int count = drmGetDevices2(0, devices, 16);
	int fd = -1;
	for (int i = 0; i < count && fd < 0; i++) {
		if ((devices[i]->available_nodes & (1 << DRM_NODE_RENDER)) == 0)
			continue;
		int candidate = open(devices[i]->nodes[DRM_NODE_RENDER],
			O_RDWR | O_CLOEXEC);
		if (candidate < 0)
			continue;
		drmVersionPtr version = drmGetVersion(candidate);
		if (version != NULL && strcmp(version->name, "amdgpu") == 0)
			fd = candidate;
		else
			close(candidate);
		drmFreeVersion(version);
	}
	if (count > 0)
		drmFreeDevices(devices, count);

	if (fd < 0) {
		printf("skip GPU mapping: no amdgpu render node\n");
		return;
	}

	uint32_t major, minor;
	amdgpu_device_handle device;
	if (amdgpu_device_initialize(fd, &major, &minor, &device) != 0) {
		printf("FAIL GPU mapping: amdgpu_device_initialize\n");
		sFailures++;
		close(fd);
		return;
	}

	struct amdgpu_bo_alloc_request request;
	memset(&request, 0, sizeof(request));
	request.alloc_size = B_PAGE_SIZE;
	request.phys_alignment = B_PAGE_SIZE;
	request.preferred_heap = AMDGPU_GEM_DOMAIN_GTT;

	amdgpu_bo_handle buffer;
	void* bits = NULL;
	if (amdgpu_bo_alloc(device, &request, &buffer) != 0) {
		printf("FAIL GPU mapping: amdgpu_bo_alloc\n");
		sFailures++;
	} else {
		if (amdgpu_bo_cpu_map(buffer, &bits) != 0) {
			printf("FAIL GPU mapping: amdgpu_bo_cpu_map\n");
			sFailures++;
		} else {
			check("GPU buffer mapping (kernel area)", bits, false);
			amdgpu_bo_cpu_unmap(buffer);
		}
		amdgpu_bo_free(buffer);
	}

	amdgpu_device_deinitialize(device);
	close(fd);
}


int
main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);

	void* bits;
	area_id own = create_area("a4 own area", &bits, B_ANY_ADDRESS,
		B_PAGE_SIZE, B_NO_LOCK, B_READ_AREA | B_WRITE_AREA);
	if (own < 0) {
		printf("FAIL create_area: %s\n", strerror(own));
		return 1;
	}
	check("own area", bits, true);

	void* cloneBits;
	area_id clone = clone_area("a4 clone", &cloneBits, B_ANY_ADDRESS,
		B_READ_AREA | B_WRITE_AREA, own);
	if (clone < 0) {
		printf("FAIL clone_area: %s\n", strerror(clone));
		sFailures++;
	} else {
		check("clone of it", cloneBits, true);
		delete_area(clone);
	}
	delete_area(own);

	check_gpu_mapping();

	printf("%s, %d failed\n", sFailures == 0 ? "PASS" : "FAIL", sFailures);
	return sFailures == 0 ? 0 : 1;
}
