/*
 * Copyright 2026, rations.
 * Distributed under the terms of the MIT License.
 * SPDX-License-Identifier: MIT
 *
 * What one Vulkan call costs the calling thread: wall time, and the time
 * spent in the program and in the kernel. The same source builds on RenkuOS
 * and on Linux, so the two can be compared on the same card.
 *
 *   callcost [-p] [-l] [-i libraries] [-b kind:threads] <device name part> [test ...]
 *
 * Tests (all of them when none is named):
 *   submit   an empty command buffer, signalling a timeline semaphore, with
 *            more and more memory allocated: private, mapped, exportable
 *   lists    one submission of 1 to 256 command buffers, each its own
 *   hostptr  a submission using 1 to 4 imported host buffers of 8 MiB, as a
 *            window's frames are
 *   signal   a submission with no command buffer, only the signal
 *   query    vkGetSemaphoreCounterValue
 *   round    submit, then wait for it: the round trip
 *   sparse   vkQueueBindSparse on a buffer, 1 to 256 binds of 64 KiB
 *   memory   vkAllocateMemory and vkFreeMemory, 64 KiB to 64 MiB
 *   map      the program's own writes to and reads from mapped memory
 *   fill     vkCmdFillBuffer: how fast the card writes its own memory
 *   remap    vkMapMemory and vkUnmapMemory of one small allocation, as an
 *            overlay does at every frame, with 0 to 16,384 others mapped;
 *            and what making each of those costs, as a game's start does
 *
 * -b runs threads beside the tests, to see what a busy machine changes:
 *   spin     they compute, and never enter the kernel
 *   sleep    they sleep for 50 us at a time, over and over
 *   wake     pairs of them wake each other through a condition variable
 *   touch    they map 1 MiB of memory, touch it and unmap it
 *   query    they query the timeline semaphore: the cheapest GPU call
 *   alloc    they allocate and free 64 KiB of the card's memory
 *
 * -p raises the measuring thread above them (RenkuOS only), so what is left of
 * a wait is the driver's own threads' waiting for a CPU.
 *
 * -l puts the load's threads below normal priority (RenkuOS only), where the
 * driver's threads always go first: what a fix of their priority would give.
 *
 * -i loads that many more libraries first, as a large program has.
 *
 * Every loop is short; the whole program takes a few seconds, and only
 * "fill" gives the card real work (32 fills of 64 MiB).
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>

#ifdef __HAIKU__
#include <OS.h>
#else
#include <sys/resource.h>
#endif

#include <vulkan/vulkan.h>

#define WAIT_NS 5000000000ull
#define KIB 1024ull
#define MIB (1024ull * KIB)

#define CHECK(call) do { \
	VkResult r_ = (call); \
	if (r_ != VK_SUCCESS) { \
		fprintf(stderr, "%s:%d: %s: %d\n", __FILE__, __LINE__, #call, (int)r_); \
		exit(1); \
	} \
} while (0)

static VkInstance instance;
static VkPhysicalDevice physical;
static VkDevice device;
static VkQueue queue;
static uint32_t family;
static VkPhysicalDeviceMemoryProperties memory;
static VkCommandPool pool;
static VkCommandBuffer empty;
static VkSemaphore timeline;
static uint64_t point;
static int sparse_ok, export_ok, host_ok;
static int thread_count;	/* the background load's */

/* ---- Time ------------------------------------------------------------ */

struct stamp {
	double wall, user, kernel;	/* microseconds; the calling thread's */
};

static struct stamp
now(void)
{
	struct stamp s;
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	s.wall = ts.tv_sec * 1e6 + ts.tv_nsec / 1e3;
#ifdef __HAIKU__
	thread_info info;
	get_thread_info(find_thread(NULL), &info);
	s.user = info.user_time;
	s.kernel = info.kernel_time;
#else
	struct rusage u;
	getrusage(RUSAGE_THREAD, &u);
	s.user = u.ru_utime.tv_sec * 1e6 + u.ru_utime.tv_usec;
	s.kernel = u.ru_stime.tv_sec * 1e6 + u.ru_stime.tv_usec;
#endif
	return s;
}

static void
report(const char *what, struct stamp a, struct stamp b, unsigned count)
{
	printf("%-46s %9.2f us  user %8.2f  kernel %8.2f  (x%u)\n", what,
		(b.wall - a.wall) / count, (b.user - a.user) / count,
		(b.kernel - a.kernel) / count, count);
	fflush(stdout);
}

/* ---- Setup ----------------------------------------------------------- */

static int
has_extension(const char *name)
{
	uint32_t n = 0;
	int found = 0;

	CHECK(vkEnumerateDeviceExtensionProperties(physical, NULL, &n, NULL));
	VkExtensionProperties *e = calloc(n, sizeof(*e));
	CHECK(vkEnumerateDeviceExtensionProperties(physical, NULL, &n, e));
	for (uint32_t i = 0; i < n; i++)
		found |= strcmp(e[i].extensionName, name) == 0;
	free(e);
	return found;
}

static void
setup(const char *part)
{
	VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
		.pApplicationName = "callcost", .apiVersion = VK_API_VERSION_1_3 };
	VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
		.pApplicationInfo = &app };
	VkPhysicalDevice all[16];
	VkPhysicalDeviceProperties props;
	uint32_t n = 16;

	CHECK(vkCreateInstance(&ici, NULL, &instance));
	VkResult r = vkEnumeratePhysicalDevices(instance, &n, all);
	if (r != VK_SUCCESS && r != VK_INCOMPLETE)
		CHECK(r);
	for (uint32_t i = 0; i < n && physical == VK_NULL_HANDLE; i++) {
		vkGetPhysicalDeviceProperties(all[i], &props);
		if (strstr(props.deviceName, part) != NULL)
			physical = all[i];
	}
	if (physical == VK_NULL_HANDLE) {
		fprintf(stderr, "no Vulkan device named *%s*\n", part);
		exit(1);
	}

	VkPhysicalDeviceDriverProperties drv = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES };
	VkPhysicalDeviceProperties2 p2 = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &drv };
	vkGetPhysicalDeviceProperties2(physical, &p2);
	printf("device: %s, %s %s\n", p2.properties.deviceName, drv.driverName,
		drv.driverInfo);
	vkGetPhysicalDeviceMemoryProperties(physical, &memory);

	VkQueueFamilyProperties families[16];
	n = 16;
	vkGetPhysicalDeviceQueueFamilyProperties(physical, &n, families);
	for (family = 0; family < n; family++) {
		if (families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT)
			break;
	}
	if (family == n) {
		fprintf(stderr, "no graphics queue\n");
		exit(1);
	}

	VkPhysicalDeviceFeatures have, want = { 0 };
	vkGetPhysicalDeviceFeatures(physical, &have);
	sparse_ok = have.sparseBinding && have.sparseResidencyBuffer
		&& (families[family].queueFlags & VK_QUEUE_SPARSE_BINDING_BIT);
	want.sparseBinding = want.sparseResidencyBuffer = sparse_ok;

	const char *extensions[2];
	uint32_t extension_count = 0;
	export_ok = has_extension(VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME);
	if (export_ok)
		extensions[extension_count++] = VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME;
	host_ok = has_extension(VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME);
	if (host_ok)
		extensions[extension_count++] = VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME;

	float priority = 1.0f;
	VkDeviceQueueCreateInfo qci = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
		.queueFamilyIndex = family, .queueCount = 1,
		.pQueuePriorities = &priority };
	VkPhysicalDeviceVulkan13Features f13 = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
		.synchronization2 = VK_TRUE };
	VkPhysicalDeviceVulkan12Features f12 = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
		.pNext = &f13, .timelineSemaphore = VK_TRUE };
	VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
		.pNext = &f12, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci,
		.pEnabledFeatures = &want, .enabledExtensionCount = extension_count,
		.ppEnabledExtensionNames = extensions };
	CHECK(vkCreateDevice(physical, &dci, NULL, &device));
	vkGetDeviceQueue(device, family, 0, &queue);

	VkCommandPoolCreateInfo pci = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
		.queueFamilyIndex = family };
	CHECK(vkCreateCommandPool(device, &pci, NULL, &pool));
	VkCommandBufferAllocateInfo cai = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
		.commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
		.commandBufferCount = 1 };
	CHECK(vkAllocateCommandBuffers(device, &cai, &empty));
	VkCommandBufferBeginInfo cbi = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
		.flags = VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT };
	CHECK(vkBeginCommandBuffer(empty, &cbi));
	CHECK(vkEndCommandBuffer(empty));

	VkSemaphoreTypeCreateInfo sti = {
		.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
		.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE };
	VkSemaphoreCreateInfo sci = {
		.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &sti };
	CHECK(vkCreateSemaphore(device, &sci, NULL, &timeline));
}

/* ---- Pieces ---------------------------------------------------------- */

static void
submit(VkCommandBuffer cb)
{
	VkCommandBufferSubmitInfo ci = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
		.commandBuffer = cb };
	VkSemaphoreSubmitInfo si = {
		.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
		.semaphore = timeline, .value = ++point,
		.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT };
	VkSubmitInfo2 s = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
		.commandBufferInfoCount = cb != VK_NULL_HANDLE,
		.pCommandBufferInfos = &ci,
		.signalSemaphoreInfoCount = 1, .pSignalSemaphoreInfos = &si };

	CHECK(vkQueueSubmit2(queue, 1, &s, VK_NULL_HANDLE));
}

static void
wait_for(uint64_t value)
{
	VkSemaphoreWaitInfo wi = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
		.semaphoreCount = 1, .pSemaphores = &timeline, .pValues = &value };

	CHECK(vkWaitSemaphores(device, &wi, WAIT_NS));
}

/* The first memory type with all of want and none of avoid, or -1. */
static int
memory_type(VkMemoryPropertyFlags want, VkMemoryPropertyFlags avoid)
{
	for (uint32_t i = 0; i < memory.memoryTypeCount; i++) {
		VkMemoryPropertyFlags f = memory.memoryTypes[i].propertyFlags;
		if ((f & want) == want && (f & avoid) == 0)
			return i;
	}
	return -1;
}

static VkDeviceMemory
allocate(VkDeviceSize size, int type, int exportable)
{
	VkExportMemoryAllocateInfo ei = {
		.sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO,
		.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT };
	VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.pNext = exportable ? &ei : NULL, .allocationSize = size,
		.memoryTypeIndex = type };
	VkDeviceMemory m;

	CHECK(vkAllocateMemory(device, &ai, NULL, &m));
	return m;
}

/* ---- Tests ----------------------------------------------------------- */

static void
time_submits(const char *what, VkCommandBuffer cb, unsigned count)
{
	struct stamp a, b;

	submit(cb);
	wait_for(point);
	a = now();
	for (unsigned i = 0; i < count; i++)
		submit(cb);
	b = now();
	wait_for(point);
	report(what, a, b, count);
}

/* count allocations of 64 KiB of one kind, submits timed, all freed. */
static void
submits_with(const char *kind, int type, int exportable, int map)
{
	static const unsigned counts[] = { 256, 1024, 4096 };
	VkDeviceMemory *m = calloc(4096, sizeof(*m));
	unsigned have = 0;
	char what[64];
	void *p;

	if (type < 0) {
		printf("submit, %s: no such memory\n", kind);
		free(m);
		return;
	}
	for (unsigned c = 0; c < 3; c++) {
		for (; have < counts[c]; have++) {
			m[have] = allocate(64 * KIB, type, exportable);
			if (map) {
				CHECK(vkMapMemory(device, m[have], 0, VK_WHOLE_SIZE, 0, &p));
				*(volatile uint32_t *)p = 1;
			}
		}
		snprintf(what, sizeof(what), "submit, %u %s", have, kind);
		time_submits(what, empty, 200);
		if (thread_count > 0)
			break;		/* beside a load, one count is enough */
	}
	while (have > 0)
		vkFreeMemory(device, m[--have], NULL);
	free(m);
}

static void
test_submit(void)
{
	int local = memory_type(VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);

	time_submits("submit, nothing allocated", empty, 1000);
	submits_with("private", local, 0, 0);
	submits_with("mapped", memory_type(VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
		| VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, 0), 0, 1);
	if (export_ok)
		submits_with("exportable", local, 1, 0);
}

static void
test_lists(void)
{
	static const unsigned counts[] = { 1, 16, 64, 256 };
	VkCommandBuffer cbs[256];
	VkCommandBufferSubmitInfo ci[256];
	struct stamp a, b;
	char what[64];

	VkCommandBufferAllocateInfo cai = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
		.commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
		.commandBufferCount = 256 };
	CHECK(vkAllocateCommandBuffers(device, &cai, cbs));
	for (int i = 0; i < 256; i++) {
		VkCommandBufferBeginInfo cbi = {
			.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
			.flags = VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT };
		VkMemoryBarrier barrier = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		CHECK(vkBeginCommandBuffer(cbs[i], &cbi));
		vkCmdPipelineBarrier(cbs[i], VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
			VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &barrier, 0, NULL, 0,
			NULL);
		CHECK(vkEndCommandBuffer(cbs[i]));
		ci[i] = (VkCommandBufferSubmitInfo){
			.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
			.commandBuffer = cbs[i] };
	}
	for (unsigned c = 0; c < 4; c++) {
		a = now();
		for (int i = 0; i < 100; i++) {
			VkSemaphoreSubmitInfo si = {
				.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
				.semaphore = timeline, .value = ++point,
				.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT };
			VkSubmitInfo2 s = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
				.commandBufferInfoCount = counts[c],
				.pCommandBufferInfos = ci,
				.signalSemaphoreInfoCount = 1, .pSignalSemaphoreInfos = &si };
			CHECK(vkQueueSubmit2(queue, 1, &s, VK_NULL_HANDLE));
		}
		b = now();
		wait_for(point);
		snprintf(what, sizeof(what), "submit, %u command buffers", counts[c]);
		report(what, a, b, 100);
	}
	vkFreeCommandBuffers(device, pool, 256, cbs);
}

/* Memory of this program the driver takes: on RenkuOS only a wired area
   (B_FULL_LOCK) is accepted. */
static void *
host_memory(size_t size)
{
#ifdef __HAIKU__
	void *p = NULL;
	return create_area("callcost", &p, B_ANY_ADDRESS, size, B_FULL_LOCK,
		B_READ_AREA | B_WRITE_AREA) < 0 ? NULL : p;
#else
	void *p = mmap(NULL, size, PROT_READ | PROT_WRITE,
		MAP_PRIVATE | MAP_ANONYMOUS | MAP_POPULATE, -1, 0);
	return p == MAP_FAILED ? NULL : p;
#endif
}

static void
host_memory_free(void *p, size_t size)
{
#ifdef __HAIKU__
	(void)size;
	delete_area(area_for(p));
#else
	munmap(p, size);
#endif
}

static void
test_hostptr(void)
{
	const size_t size = 8 * MIB;
	VkDeviceMemory m[4];
	void *p[4];

	if (!host_ok) {
		printf("hostptr: not offered\n");
		return;
	}
	PFN_vkGetMemoryHostPointerPropertiesEXT properties =
		(PFN_vkGetMemoryHostPointerPropertiesEXT)vkGetDeviceProcAddr(device,
			"vkGetMemoryHostPointerPropertiesEXT");
	for (int i = 0; i < 4; i++) {
		VkMemoryHostPointerPropertiesEXT hp = {
			.sType = VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT };
		char what[64];

		p[i] = host_memory(size);
		if (p[i] == NULL) {
			fprintf(stderr, "hostptr: no memory\n");
			exit(1);
		}
		CHECK(properties(device,
			VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT, p[i], &hp));
		VkImportMemoryHostPointerInfoEXT ii = {
			.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT,
			.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT,
			.pHostPointer = p[i] };
		VkMemoryAllocateInfo ai = {
			.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &ii,
			.allocationSize = size,
			.memoryTypeIndex = (uint32_t)__builtin_ctz(hp.memoryTypeBits) };
		CHECK(vkAllocateMemory(device, &ai, NULL, &m[i]));
		snprintf(what, sizeof(what), "submit, %d imported host buffers", i + 1);
		time_submits(what, empty, 50);
	}
	for (int i = 0; i < 4; i++) {
		vkFreeMemory(device, m[i], NULL);
		host_memory_free(p[i], size);
	}
}

static void
test_signal(void)
{
	time_submits("signal only", VK_NULL_HANDLE, 1000);
}

static void
test_query(void)
{
	struct stamp a, b;
	uint64_t v;

	a = now();
	for (int i = 0; i < 2000; i++)
		CHECK(vkGetSemaphoreCounterValue(device, timeline, &v));
	b = now();
	report("query a timeline semaphore", a, b, 2000);
}

static void
test_round(void)
{
	struct stamp a, b;

	a = now();
	for (int i = 0; i < 500; i++) {
		submit(empty);
		wait_for(point);
	}
	b = now();
	report("submit and wait", a, b, 500);
}

static void
test_sparse(void)
{
	static const unsigned counts[] = { 1, 16, 64, 256 };
	const VkDeviceSize page = 64 * KIB;
	struct stamp a, b;
	char what[64];
	VkBuffer buffer;

	if (!sparse_ok) {
		printf("sparse: not offered\n");
		return;
	}
	VkBufferCreateInfo bci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		.flags = VK_BUFFER_CREATE_SPARSE_BINDING_BIT
			| VK_BUFFER_CREATE_SPARSE_RESIDENCY_BIT,
		.size = 1024 * page, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT };
	CHECK(vkCreateBuffer(device, &bci, NULL, &buffer));
	VkDeviceMemory m = allocate(256 * page,
		memory_type(VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0), 0);

	for (unsigned c = 0; c < 4; c++) {
		VkSparseMemoryBind binds[256];
		unsigned rounds = 50;

		a = now();
		for (unsigned r = 0; r < rounds; r++) {
			for (unsigned i = 0; i < counts[c]; i++) {
				/* Every second page, so that no two binds join. */
				binds[i] = (VkSparseMemoryBind){
					.resourceOffset = ((i * 2 + r) % 1024) * page,
					.size = page, .memory = m,
					.memoryOffset = ((i * 7) % 256) * page };
			}
			VkSparseBufferMemoryBindInfo bbi = { .buffer = buffer,
				.bindCount = counts[c], .pBinds = binds };
			uint64_t before = point, after = ++point;
			VkTimelineSemaphoreSubmitInfo ti = {
				.sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
				.waitSemaphoreValueCount = 1, .pWaitSemaphoreValues = &before,
				.signalSemaphoreValueCount = 1,
				.pSignalSemaphoreValues = &after };
			VkBindSparseInfo bi = { .sType = VK_STRUCTURE_TYPE_BIND_SPARSE_INFO,
				.pNext = &ti, .bufferBindCount = 1, .pBufferBinds = &bbi,
				.waitSemaphoreCount = 1, .pWaitSemaphores = &timeline,
				.signalSemaphoreCount = 1, .pSignalSemaphores = &timeline };
			CHECK(vkQueueBindSparse(queue, 1, &bi, VK_NULL_HANDLE));
		}
		b = now();
		wait_for(point);
		snprintf(what, sizeof(what), "sparse, %u binds a call", counts[c]);
		report(what, a, b, rounds);
	}
	CHECK(vkQueueWaitIdle(queue));
	vkDestroyBuffer(device, buffer, NULL);
	vkFreeMemory(device, m, NULL);
}

static void
test_memory(void)
{
	static const VkDeviceSize sizes[] = { 64 * KIB, 2 * MIB, 64 * MIB };
	int types[2] = { memory_type(VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0),
		memory_type(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
			VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
	static const char *names[2] = { "card", "system" };
	struct stamp a, b, c;
	char what[64];

	for (int t = 0; t < 2; t++) {
		if (types[t] < 0)
			continue;
		for (int s = 0; s < 3; s++) {
			VkDeviceMemory m[8];
			a = now();
			for (int i = 0; i < 8; i++)
				m[i] = allocate(sizes[s], types[t], 0);
			b = now();
			for (int i = 0; i < 8; i++)
				vkFreeMemory(device, m[i], NULL);
			c = now();
			snprintf(what, sizeof(what), "allocate %llu KiB, %s",
				(unsigned long long)(sizes[s] / KIB), names[t]);
			report(what, a, b, 8);
			snprintf(what, sizeof(what), "free %llu KiB, %s",
				(unsigned long long)(sizes[s] / KIB), names[t]);
			report(what, b, c, 8);
		}
	}
}

/* Each memory type a program can map, once: 32 MiB written, 1 MiB read. */
static void
test_map(void)
{
	const size_t size = 32 * MIB, some = 1 * MIB;
	uint8_t *source = malloc(size), *back = malloc(some);

	memset(source, 0x5a, size);
	memset(back, 0, some);
	for (uint32_t i = 0; i < memory.memoryTypeCount; i++) {
		VkMemoryPropertyFlags f = memory.memoryTypes[i].propertyFlags;
		struct stamp a, b, c, d;
		VkDeviceMemory m;
		void *p;

		if (!(f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)
			|| (f & VK_MEMORY_PROPERTY_PROTECTED_BIT)
			|| (f & VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD))
			continue;
		m = allocate(size, i, 0);
		CHECK(vkMapMemory(device, m, 0, VK_WHOLE_SIZE, 0, &p));
		a = now();
		memcpy(p, source, size);
		b = now();
		memcpy(p, source, size);
		c = now();
		memcpy(back, p, some);
		d = now();
		printf("map type %2u (%s%s%s): first write %7.0f MB/s, write %7.0f MB/s, "
			"read %7.0f MB/s\n", i,
			f & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT ? "card" : "system",
			f & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT ? ", coherent" : "",
			f & VK_MEMORY_PROPERTY_HOST_CACHED_BIT ? ", cached" : "",
			size / (b.wall - a.wall), size / (c.wall - b.wall),
			some / (d.wall - c.wall));
		vkFreeMemory(device, m, NULL);
	}
	free(source);
	free(back);
}

static void
test_remap(void)
{
	static const unsigned counts[] = { 0, 1024, 4096, 16384 };
	const int type = memory_type(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
	const unsigned most = 16384, times = 50;
	VkDeviceMemory *others = calloc(most, sizeof(*others)), m;
	unsigned have = 0;
	char what[64];
	void *p;

	if (type < 0) {
		printf("remap: no such memory\n");
		return;
	}
	m = allocate(4 * KIB, type, 0);
	for (unsigned c = 0; c < sizeof(counts) / sizeof(counts[0]); c++) {
		struct stamp a, b, t0, t1, t2, map = { 0 }, unmap = { 0 };
		const struct stamp zero = { 0 };
		const unsigned before = have;

		a = now();
		for (; have < counts[c]; have++) {
			VkMemoryAllocateInfo ai = {
				.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
				.allocationSize = 4 * KIB, .memoryTypeIndex = type };
			/* A driver may allow fewer (maxMemoryAllocationCount). */
			if (vkAllocateMemory(device, &ai, NULL, &others[have])
				!= VK_SUCCESS)
				break;
			if (vkMapMemory(device, others[have], 0, VK_WHOLE_SIZE, 0, &p)
				!= VK_SUCCESS) {
				vkFreeMemory(device, others[have], NULL);
				break;
			}
			*(volatile uint32_t *)p = have;
		}
		b = now();
		if (have > before) {
			snprintf(what, sizeof(what), "allocate and map, %u to %u mapped",
				before, have);
			report(what, a, b, have - before);
		}

		for (unsigned i = 0; i < times; i++) {
			t0 = now();
			CHECK(vkMapMemory(device, m, 0, VK_WHOLE_SIZE, 0, &p));
			t1 = now();
			*(volatile uint32_t *)p = i;
			t2 = now();
			vkUnmapMemory(device, m);
			b = now();
			map.wall += t1.wall - t0.wall;
			map.user += t1.user - t0.user;
			map.kernel += t1.kernel - t0.kernel;
			unmap.wall += b.wall - t2.wall;
			unmap.user += b.user - t2.user;
			unmap.kernel += b.kernel - t2.kernel;
		}
		snprintf(what, sizeof(what), "map, %u others mapped", have);
		report(what, zero, map, times);
		snprintf(what, sizeof(what), "unmap, %u others mapped", have);
		report(what, zero, unmap, times);
		if (have < counts[c])
			break;
	}
	/* What was written is still there: each mapping is its own memory. */
	for (unsigned i = 0; i < have; i++) {
		vkUnmapMemory(device, others[i]);
		CHECK(vkMapMemory(device, others[i], 0, VK_WHOLE_SIZE, 0, &p));
		if (*(volatile uint32_t *)p != i) {
			printf("remap: FAIL, allocation %u holds another's data\n", i);
			exit(1);
		}
		if (i == 255)	/* enough: each of these is slow without the fix */
			break;
	}
	for (unsigned i = 0; i < have; i++)
		vkFreeMemory(device, others[i], NULL);
	vkFreeMemory(device, m, NULL);
	free(others);
}

static void
test_fill(void)
{
	const VkDeviceSize size = 64 * MIB;
	VkMemoryRequirements req;
	VkCommandBuffer cb;
	VkBuffer buffer;
	struct stamp a, b;

	VkBufferCreateInfo bci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		.size = size, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT };
	CHECK(vkCreateBuffer(device, &bci, NULL, &buffer));
	vkGetBufferMemoryRequirements(device, buffer, &req);
	VkDeviceMemory m = allocate(req.size,
		memory_type(VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0), 0);
	CHECK(vkBindBufferMemory(device, buffer, m, 0));

	VkCommandBufferAllocateInfo cai = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
		.commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
		.commandBufferCount = 1 };
	CHECK(vkAllocateCommandBuffers(device, &cai, &cb));
	VkCommandBufferBeginInfo cbi = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	CHECK(vkBeginCommandBuffer(cb, &cbi));
	for (uint32_t i = 0; i < 32; i++) {
		VkMemoryBarrier barrier = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
			.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
			.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT };
		vkCmdFillBuffer(cb, buffer, 0, size, i);
		vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT,
			VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &barrier, 0, NULL, 0, NULL);
	}
	CHECK(vkEndCommandBuffer(cb));
	a = now();
	submit(cb);
	wait_for(point);
	b = now();
	printf("fill: %.1f GB/s\n", 32.0 * size / (b.wall - a.wall) / 1e3);
	vkFreeCommandBuffers(device, pool, 1, &cb);
	vkDestroyBuffer(device, buffer, NULL);
	vkFreeMemory(device, m, NULL);
}

/* ---- Background load ------------------------------------------------- */

#define MAX_THREADS 64

static atomic_int stop;
static pthread_t threads[MAX_THREADS];
static struct pair {
	pthread_mutex_t lock;
	pthread_cond_t cond;
	int turn;
} pairs[MAX_THREADS / 2];

static void *
load_spin(void *arg)
{
	volatile unsigned n = 0;

	(void)arg;
	while (!stop)
		n++;
	return NULL;
}

static void *
load_sleep(void *arg)
{
	struct timespec ts = { 0, 50000 };

	(void)arg;
	while (!stop)
		nanosleep(&ts, NULL);
	return NULL;
}

static void *
load_wake(void *arg)
{
	int index = (int)(intptr_t)arg, me = index & 1;
	struct pair *p = &pairs[index / 2];

	pthread_mutex_lock(&p->lock);
	while (!stop) {
		while (p->turn != me && !stop)
			pthread_cond_wait(&p->cond, &p->lock);
		p->turn = !me;
		pthread_cond_signal(&p->cond);
	}
	pthread_mutex_unlock(&p->lock);
	return NULL;
}

static void *
load_touch(void *arg)
{
	(void)arg;
	while (!stop) {
		char *p = mmap(NULL, MIB, PROT_READ | PROT_WRITE,
			MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (p == MAP_FAILED)
			break;
		for (size_t i = 0; i < MIB; i += 4096)
			p[i] = 1;
		munmap(p, MIB);
	}
	return NULL;
}

static void *
load_query(void *arg)
{
	uint64_t v;

	(void)arg;
	while (!stop)
		CHECK(vkGetSemaphoreCounterValue(device, timeline, &v));
	return NULL;
}

static void *
load_alloc(void *arg)
{
	int type = memory_type(VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);

	(void)arg;
	while (!stop)
		vkFreeMemory(device, allocate(64 * KIB, type, 0), NULL);
	return NULL;
}

/* Up to count shared libraries from the system's folder, never closed.
   Not the ones that start things: only names of common, plain libraries. */
static int
load_libraries(int count)
{
#ifdef __HAIKU__
	static const char *folder = "/boot/system/lib";
#else
	static const char *folder = "/usr/lib/x86_64-linux-gnu";
#endif
	DIR *dir = opendir(folder);
	struct dirent *e;
	int loaded = 0;

	while (dir != NULL && loaded < count && (e = readdir(dir)) != NULL) {
		char path[1024];
		if (strncmp(e->d_name, "libicu", 6) != 0
			&& strncmp(e->d_name, "libav", 5) != 0
			&& strncmp(e->d_name, "libboost", 8) != 0
			&& strncmp(e->d_name, "libQt", 5) != 0
			&& strncmp(e->d_name, "libx", 4) != 0
			&& strncmp(e->d_name, "libp", 4) != 0
			&& strncmp(e->d_name, "libg", 4) != 0)
			continue;
		if (strstr(e->d_name, ".so") == NULL)
			continue;
		snprintf(path, sizeof(path), "%s/%s", folder, e->d_name);
		loaded += dlopen(path, RTLD_LAZY | RTLD_LOCAL) != NULL;
	}
	if (dir != NULL)
		closedir(dir);
	return loaded;
}

static int
load_start(const char *spec)
{
	static const struct {
		const char *name;
		void *(*run)(void *);
	} kinds[] = { { "spin", load_spin }, { "sleep", load_sleep },
		{ "wake", load_wake }, { "touch", load_touch },
		{ "query", load_query }, { "alloc", load_alloc } };
	const char *colon = strchr(spec, ':');
	int n = colon != NULL ? atoi(colon + 1) : 0;

	if (n < 1 || n > MAX_THREADS)
		return 0;
	for (int k = 0; k < 6; k++) {
		if (strlen(kinds[k].name) != (size_t)(colon - spec)
			|| strncmp(kinds[k].name, spec, colon - spec) != 0)
			continue;
		if (kinds[k].run == load_wake)
			n &= ~1;
		for (int i = 0; i < MAX_THREADS / 2; i++) {
			pthread_mutex_init(&pairs[i].lock, NULL);
			pthread_cond_init(&pairs[i].cond, NULL);
		}
		while (thread_count < n && pthread_create(&threads[thread_count], NULL,
				kinds[k].run, (void *)(intptr_t)thread_count) == 0)
			thread_count++;
		printf("beside it: %d threads, %.*s\n", thread_count,
			(int)(colon - spec), spec);
		return 1;
	}
	return 0;
}

static void
load_stop(void)
{
	stop = 1;
	for (int i = 0; i < MAX_THREADS / 2 && thread_count > 0; i++) {
		pthread_mutex_lock(&pairs[i].lock);
		pthread_cond_broadcast(&pairs[i].cond);
		pthread_mutex_unlock(&pairs[i].lock);
	}
	while (thread_count > 0)
		pthread_join(threads[--thread_count], NULL);
}

static const struct {
	const char *name;
	void (*run)(void);
} tests[] = {
	{ "submit", test_submit }, { "lists", test_lists },
	{ "hostptr", test_hostptr }, { "signal", test_signal },
	{ "query", test_query }, { "round", test_round },
	{ "sparse", test_sparse }, { "memory", test_memory },
	{ "map", test_map }, { "fill", test_fill },
	{ "remap", test_remap },
};

int
main(int argc, char **argv)
{
	const int count = sizeof(tests) / sizeof(tests[0]);
	const char *load = NULL;

	int raise = 0, lower = 0;

	for (; argc > 1 && (strcmp(argv[1], "-p") == 0
			|| strcmp(argv[1], "-l") == 0); argc--, argv++) {
		if (argv[1][1] == 'p')
			raise = 1;
		else
			lower = 1;
	}
	if (argc > 2 && strcmp(argv[1], "-i") == 0) {
		printf("%d libraries loaded\n", load_libraries(atoi(argv[2])));
		argc -= 2;
		argv += 2;
	}
	if (argc > 2 && strcmp(argv[1], "-b") == 0) {
		load = argv[2];
		argc -= 2;
		argv += 2;
	}
	if (argc < 2) {
		fprintf(stderr, "usage: callcost [-p] [-l] [-i libraries] [-b kind:threads] <device name part> "
			"[test ...]\n");
		return 2;
	}
	for (int a = 2; a < argc; a++) {
		int known = 0;
		for (int t = 0; t < count; t++)
			known |= strcmp(argv[a], tests[t].name) == 0;
		if (!known) {
			fprintf(stderr, "no test named %s\n", argv[a]);
			return 2;
		}
	}
	setup(argv[1]);
	if (load != NULL && !load_start(load)) {
		fprintf(stderr, "-b takes spin, sleep, wake, touch, query or alloc, "
			"and 1 to %d threads: spin:6\n", MAX_THREADS);
		return 2;
	}
	if (lower) {
#ifdef __HAIKU__
		for (int i = 0; i < thread_count; i++)
			set_thread_priority(get_pthread_thread_id(threads[i]),
				B_LOW_PRIORITY);
#else
		fprintf(stderr, "-l: only on RenkuOS\n");
#endif
	}
	/* After the load's threads, which would take the priority too. */
	if (raise) {
#ifdef __HAIKU__
		set_thread_priority(find_thread(NULL), B_URGENT_DISPLAY_PRIORITY);
#else
		fprintf(stderr, "-p: only on RenkuOS\n");
#endif
	}
	for (int t = 0; t < count; t++) {
		int wanted = argc == 2;
		for (int a = 2; a < argc; a++)
			wanted |= strcmp(argv[a], tests[t].name) == 0;
		if (wanted)
			tests[t].run();
	}
	load_stop();
	CHECK(vkDeviceWaitIdle(device));
	vkDestroySemaphore(device, timeline, NULL);
	vkDestroyCommandPool(device, pool, NULL);
	vkDestroyDevice(device, NULL);
	vkDestroyInstance(instance, NULL);
	return 0;
}
