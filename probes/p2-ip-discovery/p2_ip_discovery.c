/*
 * P2: read an AMD card's IP discovery table under RenkuOS, and log it.
 *
 * Design: docs/design/M0-shared-core.md section 8. In short:
 *  - a legacy driver that does its whole job in init_driver() and then fails,
 *    so it is unloaded at once and publishes nothing (legacy_drivers.cpp,
 *    load_driver());
 *  - it reserves the PCI device, maps BAR5 into the kernel only, uncached,
 *    and gives up if memory decoding is off (it never turns it on);
 *  - its only register writes are to MM_INDEX and MM_INDEX_HI, the way
 *    amdgpu reads VRAM before its aperture is set up;
 *  - the table is untrusted input: every offset and size is checked against
 *    the bytes read before it is used.
 *
 * Built against RenkuOS hrev60072+1745 (a99b785b). Public headers only.
 *
 * Copyright 2026, the renku-gpu contributors.
 *
 * The register offsets, the read sequence and the table layouts follow
 * Linux 7.3's amdgpu: drivers/gpu/drm/amd/include/discovery.h,
 * amdgpu/amdgpu_discovery.c and amdgpu/amdgpu_device.c,
 * Copyright 2018 Advanced Micro Devices, Inc. No code was copied; the
 * layouts are re-expressed as byte offsets. That source is under the same
 * licence as this file:
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE COPYRIGHT HOLDER(S) OR AUTHOR(S) BE LIABLE FOR ANY CLAIM, DAMAGES OR
 * OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
 * ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
 * OTHER DEALINGS IN THE SOFTWARE.
 */

#include <Drivers.h>
#include <KernelExport.h>
#include <OS.h>
#include <PCI.h>

#include <stdlib.h>
#include <string.h>


#define NAME "p2_ip_discovery"
#define LOG(fmt, ...) dprintf(NAME ": " fmt "\n", ##__VA_ARGS__)

int32 api_version = B_CUR_DRIVER_API_VERSION;

/* The card under test: RX 9060 XT (R3 section 1.1, read with listdev). */
#define AMD_VENDOR_ID		0x1002
#define TARGET_DEVICE_ID	0x7590

/* Registers, as 32-bit word offsets into BAR5 (amdgpu_discovery.c:142-151;
 * BAR5 for every card from Bonaire on, amdgpu_device.c:3906-3907). */
#define mmMM_INDEX				0x0
#define mmMM_DATA				0x1
#define mmMM_INDEX_HI			0x6
#define mmDRIVER_SCRATCH_0		0x94
#define mmDRIVER_SCRATCH_1		0x95
#define mmDRIVER_SCRATCH_2		0x96
#define mmRCC_CONFIG_MEMSIZE	0xde3
#define mmMP0_SMN_C2PMSG_33		0x16061
#define HIGHEST_REGISTER		mmMP0_SMN_C2PMSG_33

/* amdgpu_discovery.h:29-30 */
#define DISCOVERY_TMR_SIZE		(10 << 10)
#define DISCOVERY_TMR_OFFSET	(64 << 10)
/* Ours. Linux takes DRIVER_SCRATCH_2 unbounded (amdgpu_discovery.c:350-358). */
#define MAX_BINARY_SIZE			(64 << 10)

/* include/discovery.h:28-33 */
#define BINARY_SIGNATURE			0x28211407
#define DISCOVERY_TABLE_SIGNATURE	0x53445049
#define GC_TABLE_ID					0x4347
#define HARVEST_TABLE_SIGNATURE		0x56524148
#define VCN_INFO_TABLE_ID			0x004E4356
#define MALL_INFO_TABLE_ID			0x4C4C414D

/* include/discovery.h:36-44; amdgpu checks tables 0..MALL_INFO
 * (amdgpu_discovery.c:758-762). */
enum {
	IP_DISCOVERY = 0,
	GC,
	HARVEST_INFO,
	VCN_INFO,
	MALL_INFO,
	CHECKED_TABLES
};

/* Byte offsets in the packed structures of include/discovery.h. */
/* binary_header, :56-65 */
#define BH_SIGNATURE		0
#define BH_VERSION_MAJOR	4
#define BH_VERSION_MINOR	6
#define BH_CHECKSUM			8
#define BH_SIZE				10
#define BH_TABLE_LIST_V1	12
/* binary_header_v2, :67-78 */
#define BH2_NUM_TABLES		12
#define BH2_TABLE_LIST		16
/* table_info, :48-54 */
#define TI_OFFSET			0
#define TI_CHECKSUM			2
#define TI_SIZEOF			8
/* ip_discovery_header, :87-103 */
#define IH_SIGNATURE		0
#define IH_VERSION			4
#define IH_SIZE				6
#define IH_NUM_DIES			12
#define IH_DIE_INFO			14
#define IH_MAX_DIES			16
#define IH_FLAGS			78	/* bit 0: base_addr_64_bit, version 4 */
#define IH_SIZEOF			80
/* die_info, :80-84 */
#define DI_DIE_ID			0
#define DI_DIE_OFFSET		2
#define DI_SIZEOF			4
/* die_header, :161-165 */
#define DH_DIE_ID			0
#define DH_NUM_IPS			2
#define DH_SIZEOF			4
/* ip, ip_v3, ip_v4, :105-159: the same 8 bytes, then the base addresses */
#define IP_HW_ID			0
#define IP_INSTANCE			2
#define IP_NUM_BASE			3
#define IP_MAJOR			4
#define IP_MINOR			5
#define IP_REVISION			6
#define IP_NIBBLES			7	/* low: harvest (v1) or sub_revision (v3, v4) */
#define IP_SIZEOF			8
/* gpu_info_header, vcn_info_header, mall_info_header, :182-187, :384-413 */
#define TH_ID				0
#define TH_SIZE				8
#define TH_SIZEOF			12
/* harvest_table, :368-382 */
#define HT_SIGNATURE		0
#define HT_LIST				8
#define HT_ENTRIES			32
#define HT_SIZEOF			(HT_LIST + HT_ENTRIES * 4)

/* amdgpu_ip.h:75-77: amdgpu skips entries outside these. */
#define HWIP_MAX_INSTANCE	48
#define HW_ID_MAX			300


static pci_module_info* sPci;
static volatile uint8* sMmio;


static uint32
rreg(uint32 reg)
{
	return *(volatile uint32*)(sMmio + reg * 4);
}


static void
wreg(uint32 reg, uint32 value)
{
	*(volatile uint32*)(sMmio + reg * 4) = value;
}


/* amdgpu_device_mm_access() (amdgpu_device.c:717-752), reading only.
 * pos and size are multiples of 4 (checked by the callers). */
static void
vram_read(uint64 pos, uint8* buffer, size_t size)
{
	uint32 hi = ~(uint32)0;
	uint64 last = pos + size;

	for (; pos < last; pos += 4, buffer += 4) {
		uint32 tmp = (uint32)(pos >> 31);
		uint32 value;

		wreg(mmMM_INDEX, (uint32)pos | 0x80000000);
		if (tmp != hi) {
			wreg(mmMM_INDEX_HI, tmp);
			hi = tmp;
		}
		value = rreg(mmMM_DATA);
		memcpy(buffer, &value, 4);
	}
}


/* Bounds-checked little-endian reads from the table. Each returns false if
 * [offset, offset + width) is not inside [0, limit). */
static bool
in_bounds(size_t offset, size_t width, size_t limit)
{
	return offset <= limit && width <= limit - offset;
}


static bool
get8(const uint8* bin, size_t limit, size_t offset, uint8* _value)
{
	if (!in_bounds(offset, 1, limit))
		return false;
	*_value = bin[offset];
	return true;
}


static bool
get16(const uint8* bin, size_t limit, size_t offset, uint16* _value)
{
	if (!in_bounds(offset, 2, limit))
		return false;
	*_value = (uint16)(bin[offset] | (bin[offset + 1] << 8));
	return true;
}


static bool
get32(const uint8* bin, size_t limit, size_t offset, uint32* _value)
{
	if (!in_bounds(offset, 4, limit))
		return false;
	*_value = (uint32)bin[offset] | ((uint32)bin[offset + 1] << 8)
		| ((uint32)bin[offset + 2] << 16) | ((uint32)bin[offset + 3] << 24);
	return true;
}


/* amdgpu_discovery_calculate_checksum() (amdgpu_discovery.c:461-469) */
static uint16
byte_sum(const uint8* data, size_t size)
{
	uint16 sum = 0;
	size_t i;

	for (i = 0; i < size; i++)
		sum += data[i];
	return sum;
}


/* FNV-1a, only to tell whether two runs read the same bytes. */
static uint32
fnv1a(const uint8* data, size_t size)
{
	uint32 hash = 2166136261u;
	size_t i;

	for (i = 0; i < size; i++) {
		hash ^= data[i];
		hash *= 16777619u;
	}
	return hash;
}


/* Returns the byte offset of table_info[table], or 0 if there is none. */
static size_t
table_info_offset(const uint8* bin, size_t limit, uint16 versionMajor,
	int table)
{
	/* amdgpu_discovery_get_table_info_from_bin() (amdgpu_discovery.c:581-598) */
	if (versionMajor == 2) {
		uint16 numTables;
		if (!get16(bin, limit, BH2_NUM_TABLES, &numTables))
			return 0;
		/* Linux does not compare table with num_tables. */
		if (table >= numTables) {
			LOG("  table %d: beyond num_tables %u", table, numTables);
			return 0;
		}
		return BH2_TABLE_LIST + (size_t)table * TI_SIZEOF;
	}
	if (versionMajor <= 1)
		return BH_TABLE_LIST_V1 + (size_t)table * TI_SIZEOF;
	return 0;
}


/* amdgpu_discovery_table_check() (amdgpu_discovery.c:618-698), with bounds. */
static bool
check_table(const uint8* bin, size_t limit, uint16 versionMajor, int table,
	uint16* _offset)
{
	static const char* const kNames[CHECKED_TABLES]
		= { "ip discovery", "gc", "harvest", "vcn", "mall" };
	size_t info = table_info_offset(bin, limit, versionMajor, table);
	uint16 offset, checksum;
	uint32 signature = 0, expected = 0, size = 0;
	bool checkSignatureAndSum = true;

	*_offset = 0;
	if (info == 0 || !get16(bin, limit, info + TI_OFFSET, &offset)
		|| !get16(bin, limit, info + TI_CHECKSUM, &checksum)) {
		LOG("  %s table: no table_info", kNames[table]);
		return false;
	}
	if (offset == 0) {
		LOG("  %s table: absent (offset 0)", kNames[table]);
		return true;
	}

	switch (table) {
		case IP_DISCOVERY: {
			uint16 size16;
			if (!get32(bin, limit, offset + IH_SIGNATURE, &signature)
				|| !get16(bin, limit, offset + IH_SIZE, &size16))
				goto outside;
			size = size16;
			expected = DISCOVERY_TABLE_SIGNATURE;
			break;
		}
		case GC: {
			/* Linux reads the low 16 bits of the 32-bit size. */
			uint16 size16;
			if (!get32(bin, limit, offset + TH_ID, &signature)
				|| !get16(bin, limit, offset + TH_SIZE, &size16))
				goto outside;
			size = size16;
			expected = GC_TABLE_ID;
			break;
		}
		case HARVEST_INFO:
			if (!get32(bin, limit, offset + HT_SIGNATURE, &signature))
				goto outside;
			size = HT_SIZEOF;
			expected = HARVEST_TABLE_SIGNATURE;
			break;
		case VCN_INFO:
			if (!get32(bin, limit, offset + TH_ID, &signature)
				|| !get32(bin, limit, offset + TH_SIZE, &size))
				goto outside;
			expected = VCN_INFO_TABLE_ID;
			break;
		case MALL_INFO:
			if (!get32(bin, limit, offset + TH_ID, &signature)
				|| !get32(bin, limit, offset + TH_SIZE, &size))
				goto outside;
			expected = MALL_INFO_TABLE_ID;
			/* amdgpu does not check this one. */
			checkSignatureAndSum = false;
			break;
	}

	LOG("  %s table: offset %u size %" B_PRIu32 " signature 0x%08" B_PRIx32,
		kNames[table], offset, size, signature);
	if (!checkSignatureAndSum)
		return true;

	if (signature != expected) {
		LOG("  %s table: bad signature, expected 0x%08" B_PRIx32,
			kNames[table], expected);
		return false;
	}
	/* The bound Linux leaves out: the table must lie inside what was read. */
	if (!in_bounds(offset, size, limit)) {
		LOG("  %s table: size runs past the %lu bytes read", kNames[table],
			(unsigned long)limit);
		return false;
	}
	if (byte_sum(bin + offset, size) != checksum) {
		LOG("  %s table: checksum 0x%04x, expected 0x%04x", kNames[table],
			byte_sum(bin + offset, size), checksum);
		return false;
	}
	LOG("  %s table: signature and checksum ok", kNames[table]);
	*_offset = offset;
	return true;

outside:
	LOG("  %s table: header at %u runs past the bytes read", kNames[table],
		offset);
	return false;
}


/* The walk of amdgpu_discovery_reg_base_init() (amdgpu_discovery.c:1733-1930),
 * logging instead of storing, with bounds. */
static bool
log_ip_blocks(const uint8* bin, size_t limit, uint16 tableOffset)
{
	uint16 version, numDies;
	uint8 flags;
	bool reg64;
	uint16 die;

	if (!get16(bin, limit, tableOffset + IH_VERSION, &version)
		|| !get16(bin, limit, tableOffset + IH_NUM_DIES, &numDies)
		|| !get8(bin, limit, tableOffset + IH_FLAGS, &flags)
		|| !in_bounds(tableOffset, IH_SIZEOF, limit)) {
		LOG("ip discovery header runs past the bytes read");
		return false;
	}
	reg64 = (flags & 1) != 0;
	LOG("ip discovery: version %u, dies %u, 64-bit base addresses %s", version,
		numDies, reg64 ? "yes" : "no");
	if (numDies > IH_MAX_DIES) {
		LOG("ip discovery: more than %d dies", IH_MAX_DIES);
		return false;
	}

	for (die = 0; die < numDies; die++) {
		size_t info = tableOffset + IH_DIE_INFO + (size_t)die * DI_SIZEOF;
		uint16 dieId, dieOffset, numIps, ip;
		size_t ipOffset;

		if (!get16(bin, limit, info + DI_DIE_ID, &dieId)
			|| !get16(bin, limit, info + DI_DIE_OFFSET, &dieOffset)
			|| !get16(bin, limit, (size_t)dieOffset + DH_NUM_IPS, &numIps)) {
			LOG("die %u: header runs past the bytes read", die);
			return false;
		}
		LOG("die %u: id %u, offset %u, %u ip entries", die, dieId, dieOffset,
			numIps);

		ipOffset = (size_t)dieOffset + DH_SIZEOF;
		for (ip = 0; ip < numIps; ip++) {
			uint16 hwId;
			uint8 instance, numBase, major, minor, revision, nibbles;
			size_t entrySize;

			if (!get16(bin, limit, ipOffset + IP_HW_ID, &hwId)
				|| !get8(bin, limit, ipOffset + IP_INSTANCE, &instance)
				|| !get8(bin, limit, ipOffset + IP_NUM_BASE, &numBase)
				|| !get8(bin, limit, ipOffset + IP_MAJOR, &major)
				|| !get8(bin, limit, ipOffset + IP_MINOR, &minor)
				|| !get8(bin, limit, ipOffset + IP_REVISION, &revision)
				|| !get8(bin, limit, ipOffset + IP_NIBBLES, &nibbles)) {
				LOG("die %u ip %u: entry at %lu runs past the bytes read", die,
					ip, (unsigned long)ipOffset);
				return false;
			}
			entrySize = IP_SIZEOF + (size_t)numBase * (reg64 ? 8 : 4);
			if (!in_bounds(ipOffset, entrySize, limit)) {
				LOG("die %u ip %u: base addresses run past the bytes read",
					die, ip);
				return false;
			}
			LOG("ip hw_id %u inst %u v%u.%u.%u nibbles 0x%02x bases %u%s",
				hwId, instance, major, minor, revision, nibbles, numBase,
				(instance >= HWIP_MAX_INSTANCE || hwId >= HW_ID_MAX)
					? " (amdgpu would skip this entry)" : "");
			ipOffset += entrySize;
		}
	}
	return true;
}


static void
log_harvest_table(const uint8* bin, size_t limit, uint16 offset)
{
	int i, listed = 0;

	if (offset == 0)
		return;
	for (i = 0; i < HT_ENTRIES; i++) {
		size_t entry = offset + HT_LIST + (size_t)i * 4;
		uint16 hwId;
		uint8 instance;
		if (!get16(bin, limit, entry, &hwId) || !get8(bin, limit, entry + 2,
				&instance))
			return;
		if (hwId == 0)
			continue;
		LOG("harvest: hw_id %u inst %u", hwId, instance);
		listed++;
	}
	LOG("harvest: %d entries", listed);
}


/* Reads and checks the table. Returns B_OK only if every check passed. */
static status_t
read_discovery(void)
{
	uint32 msg = 0, memSize, signature;
	uint64 vramBytes, offset;
	uint32 size = DISCOVERY_TMR_SIZE;
	uint16 versionMajor, versionMinor, binarySize, checksum;
	uint16 tableOffsets[CHECKED_TABLES];
	uint8* bin;
	status_t status = B_ERROR;
	int i;

	/* amdgpu_discovery_get_tmr_info() (amdgpu_discovery.c:288-375) */
	for (i = 0; i < 2000; i++) {
		msg = rreg(mmMP0_SMN_C2PMSG_33);
		if ((msg & 0x80000000) != 0)
			break;
		snooze(1000);
	}
	LOG("C2PMSG_33 0x%08" B_PRIx32 " after %d polls", msg, i);

	memSize = rreg(mmRCC_CONFIG_MEMSIZE);
	LOG("RCC_CONFIG_MEMSIZE %" B_PRIu32 " MiB", memSize);
	if (memSize == 0xffffffff) {
		LOG("the card does not answer");
		return ENXIO;
	}
	if (memSize == 0) {
		LOG("table in system memory (an APU): not handled by this probe");
		return B_NOT_SUPPORTED;
	}
	vramBytes = (uint64)memSize << 20;
	if (vramBytes < DISCOVERY_TMR_OFFSET)
		return B_BAD_DATA;
	offset = vramBytes - DISCOVERY_TMR_OFFSET;

	vram_read(offset, (uint8*)&signature, 4);
	if (signature == BINARY_SIGNATURE) {
		LOG("signature at the default offset 0x%" B_PRIx64, offset);
	} else {
		uint32 scratchSize = rreg(mmDRIVER_SCRATCH_2);
		LOG("no signature at 0x%" B_PRIx64 " (0x%08" B_PRIx32
			"), DRIVER_SCRATCH_2 %" B_PRIu32, offset, signature, scratchSize);
		if (scratchSize != 0) {
			uint64 scratchOffset = (uint64)rreg(mmDRIVER_SCRATCH_1) << 32
				| rreg(mmDRIVER_SCRATCH_0);
			if (scratchSize < BH2_TABLE_LIST || scratchSize > MAX_BINARY_SIZE
				|| (scratchSize % 4) != 0 || (scratchOffset % 4) != 0
				|| scratchOffset > vramBytes
				|| scratchSize > vramBytes - scratchOffset) {
				LOG("DRIVER_SCRATCH gives offset 0x%" B_PRIx64 " size %"
					B_PRIu32 ": refused", scratchOffset, scratchSize);
				return B_BAD_DATA;
			}
			offset = scratchOffset;
			size = scratchSize;
		}
		/* Otherwise Linux goes on at the default offset, and the signature
		 * check below fails. */
	}

	bin = (uint8*)malloc(size);
	if (bin == NULL)
		return B_NO_MEMORY;
	vram_read(offset, bin, size);
	LOG("read %" B_PRIu32 " bytes at VRAM offset 0x%" B_PRIx64, size, offset);

	/* amdgpu_discovery_init() (amdgpu_discovery.c:703-765) */
	get32(bin, size, BH_SIGNATURE, &signature);
	get16(bin, size, BH_VERSION_MAJOR, &versionMajor);
	get16(bin, size, BH_VERSION_MINOR, &versionMinor);
	get16(bin, size, BH_CHECKSUM, &checksum);
	get16(bin, size, BH_SIZE, &binarySize);
	LOG("binary: signature 0x%08" B_PRIx32 " version %u.%u size %u",
		signature, versionMajor, versionMinor, binarySize);
	if (signature != BINARY_SIGNATURE) {
		LOG("binary: bad signature");
		goto out;
	}
	/* The bound Linux leaves out (amdgpu_discovery.c:744-756). */
	if (binarySize < BH_SIZE + 2 || binarySize > size) {
		LOG("binary: size %u outside [%d, %" B_PRIu32 "]", binarySize,
			BH_SIZE + 2, size);
		goto out;
	}
	if (byte_sum(bin + BH_SIZE, binarySize - BH_SIZE) != checksum) {
		LOG("binary: checksum 0x%04x, expected 0x%04x",
			byte_sum(bin + BH_SIZE, binarySize - BH_SIZE), checksum);
		goto out;
	}
	LOG("binary: checksum ok, fnv1a 0x%08" B_PRIx32, fnv1a(bin, binarySize));

	for (i = 0; i < CHECKED_TABLES; i++) {
		if (!check_table(bin, size, versionMajor, i, &tableOffsets[i]))
			goto out;
	}
	if (tableOffsets[IP_DISCOVERY] == 0) {
		LOG("no ip discovery table");
		goto out;
	}
	if (!log_ip_blocks(bin, size, tableOffsets[IP_DISCOVERY]))
		goto out;
	log_harvest_table(bin, size, tableOffsets[HARVEST_INFO]);
	status = B_OK;

out:
	free(bin);
	return status;
}


static status_t
probe_device(const pci_info* info)
{
	const uint32 needed = (HIGHEST_REGISTER + 1) * 4;
	uint32 phys = info->u.h0.base_registers[5];
	uint32 barSize = info->u.h0.base_register_sizes[5];
	uint8 barFlags = info->u.h0.base_register_flags[5];
	uint16 command;
	void* address = NULL;
	area_id area;
	status_t status;

	LOG("found %04x:%04x rev 0x%02x at %u:%u:%u", info->vendor_id,
		info->device_id, info->revision, info->bus, info->device,
		info->function);

	status = sPci->reserve_device(info->bus, info->device, info->function,
		NAME, NULL);
	if (status != B_OK) {
		LOG("reserve_device failed (%s): another driver holds the card",
			strerror(status));
		return status;
	}

	command = (uint16)sPci->read_pci_config(info->bus, info->device,
		info->function, PCI_command, 2);
	if ((command & PCI_command_memory) == 0) {
		LOG("memory decoding is off (command 0x%04x): not touching the card",
			command);
		status = B_NOT_ALLOWED;
		goto unreserve;
	}

	LOG("BAR5 0x%08" B_PRIx32 " size 0x%" B_PRIx32 " flags 0x%02x", phys,
		barSize, barFlags);
	if (phys == 0 || (barFlags & PCI_address_space) != 0
		|| (barFlags & PCI_address_type) == PCI_address_type_64
		|| barSize < needed) {
		LOG("BAR5 is not a 32-bit memory BAR of at least 0x%" B_PRIx32
			" bytes", needed);
		status = B_BAD_DATA;
		goto unreserve;
	}

	area = map_physical_memory(NAME " BAR5", phys, barSize,
		B_ANY_KERNEL_ADDRESS | B_UNCACHED_MEMORY,
		B_KERNEL_READ_AREA | B_KERNEL_WRITE_AREA, &address);
	if (area < 0) {
		LOG("map_physical_memory failed: %s", strerror(area));
		status = area;
		goto unreserve;
	}
	sMmio = (volatile uint8*)address;

	status = read_discovery();
	LOG("result: %s", status == B_OK ? "PASS (all checks)" : strerror(status));

	sMmio = NULL;
	delete_area(area);

unreserve:
	sPci->unreserve_device(info->bus, info->device, info->function, NAME,
		NULL);
	return status;
}


status_t
init_hardware(void)
{
	return B_OK;
}


status_t
init_driver(void)
{
	pci_info info;
	long index;
	bool found = false;

	if (get_module(B_PCI_MODULE_NAME, (module_info**)&sPci) != B_OK)
		return ENOSYS;

	LOG("start");
	for (index = 0; sPci->get_nth_pci_info(index, &info) == B_OK; index++) {
		if (info.vendor_id != AMD_VENDOR_ID
			|| info.device_id != TARGET_DEVICE_ID
			|| (info.header_type & PCI_header_type_mask) != PCI_header_type_generic)
			continue;
		found = true;
		probe_device(&info);
	}
	if (!found)
		LOG("no %04x:%04x found", AMD_VENDOR_ID, TARGET_DEVICE_ID);
	LOG("done; unloading");

	put_module(B_PCI_MODULE_NAME);
	sPci = NULL;

	/* Fail on purpose: the driver is unloaded and publishes nothing. */
	return ENODEV;
}


void
uninit_driver(void)
{
}


const char**
publish_devices(void)
{
	return NULL;
}


device_hooks*
find_device(const char* name)
{
	return NULL;
}
