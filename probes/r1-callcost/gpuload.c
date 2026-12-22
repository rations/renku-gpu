/*
 * Copyright 2026, rations.
 * Distributed under the terms of the MIT License.
 * SPDX-License-Identifier: MIT
 *
 * RenkuOS and Linux, amdgpu: the card's clocks, load, power and temperature,
 * once a second, through the driver's own AMDGPU_INFO_SENSOR query. It only
 * reads; it changes no setting.
 *
 *   gpuload [seconds, default 10]
 */
#include <amdgpu.h>
#include <amdgpu_drm.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <xf86drm.h>

static int
open_render_node(void)
{
	drmDevicePtr devices[16];
	int fd = -1;
	int n = drmGetDevices2(0, devices, 16);

	for (int i = 0; i < n && fd < 0; i++) {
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
	if (n > 0)
		drmFreeDevices(devices, n);
	return fd;
}

int
main(int argc, char **argv)
{
	static const struct {
		unsigned type;
		const char *name;
	} sensors[] = {
		{ AMDGPU_INFO_SENSOR_GFX_SCLK, "gfx MHz" },
		{ AMDGPU_INFO_SENSOR_GFX_MCLK, "memory MHz" },
		{ AMDGPU_INFO_SENSOR_GPU_LOAD, "load %" },
		{ AMDGPU_INFO_SENSOR_GPU_AVG_POWER, "W" },
		{ AMDGPU_INFO_SENSOR_GPU_TEMP, "mC" },
	};
	int seconds = argc > 1 ? atoi(argv[1]) : 10;
	uint32_t major, minor;
	amdgpu_device_handle device;
	int fd = open_render_node();

	if (fd < 0 || amdgpu_device_initialize(fd, &major, &minor, &device) != 0) {
		fprintf(stderr, "no amdgpu render node\n");
		return 1;
	}
	for (int i = 0; i < seconds; i++) {
		for (unsigned s = 0; s < sizeof(sensors) / sizeof(sensors[0]); s++) {
			uint32_t value = 0;
			int error = amdgpu_query_sensor_info(device, sensors[s].type,
				sizeof(value), &value);
			if (error != 0)
				printf("%s: error %d   ", sensors[s].name, error);
			else
				printf("%5u %s   ", value, sensors[s].name);
		}
		printf("\n");
		fflush(stdout);
		sleep(1);
	}
	amdgpu_device_deinitialize(device);
	close(fd);
	return 0;
}
