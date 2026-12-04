# R3. AMD, the kernel side: amdgpu on the RX 9060 XT

**Question** (research plan §4, R3): what amdgpu does for the RX 9060 XT (IP versions,
firmware, start-up order, first supporting releases); how FreeBSD and OpenBSD carry amdgpu;
how far idumych's design could go.

**Status: started.** Only §1, the card's identity, is written. The rest of R3 comes after R1
and R4.

## 1. The card

### 1.1 Seen on hardware

On the AMD test machine, under RenkuOS hrev60072+1680 (nightly), read over ssh on 2026-12-04.
One boot's syslog, `/boot/system/var/log/syslog`.

| | |
|---|---|
| Product | AMD Radeon RX 9060 XT, 16 GB |
| PCI ID | `1002:7590`, revision `c0` |
| Subsystem | `1eae:8601` |
| Class | 03/00/00, VGA compatible controller |
| Behind | AMD PCIe switch ports `1002:1478` (upstream) and `1002:1479` (downstream). RenkuOS's PCI name table calls them "Navi 10 XL …" |
| Audio function | `1002:ab40`, revision 00 (function 1) |
| BARs | 0: 16 GiB, 64-bit prefetchable; 2: 256 MiB, 64-bit prefetchable; 4: 256 bytes of I/O; 5: 512 KiB of memory |
| Capabilities | vendor-specific, PM, PCIe, MSI. No MSI-X in the list. Extended: AER, Resizable BAR, Power Budgeting, Secondary PCIe, ACS, PASID, LTR, 16 and 32 GT/s physical layers, lane margining |

- **`listdev`** names the device "Unknown" (`device 7590: Unknown`), as does the syslog.
  RenkuOS's PCI name table has no entry for it.
- **No RenkuOS driver claims it.** The screen runs on the VESA or framebuffer driver. That
  last point was not checked separately.

### 1.2 What the sources say about 0x7590

- **Linux 7.3 has no entry for 0x7590.** amdgpu's PCI table ends with three catch-all
  entries: any AMD device of class VGA, display-other or accelerator, with driver data
  `CHIP_IP_DISCOVERY` (`linux-7.3/drivers/gpu/drm/amd/amdgpu/amdgpu_drv.c:2193-2206`).
- **For such a chip, the IP blocks and their versions come from the IP discovery table on
  the card.**
  - It is normally read from the top of VRAM, 64 KiB below the end
    (`amdgpu_discovery.c:323`; `DISCOVERY_TMR_OFFSET`, `amdgpu_discovery.h:30`).
  - It can also come from system memory or from a file (`amdgpu_discovery.c:378`, `:419`).
  - So the IP versions are a property of the card, and cannot be read from a table in the
    source. See §1.3.
- **libdrm names it by PCI revision** (`libdrm-2.4.134/data/amdgpu.ids:647-649`):
  - `7590, C0` is "AMD Radeon RX 9060 XT";
  - `C1` is "AMD Radeon RX 9060 XT LP";
  - `C7` is "AMD Radeon RX 9060".

  The card here is revision `c0`.
- **Mesa** has two RDNA 4 chips (`mesa-26.3.1/src/amd/common/amd_family.h:139-140`):
  - `CHIP_GFX1200`, commented "Radeon 9060";
  - `CHIP_GFX1201`, commented "Radeon 9070".

  It tells them apart for family `FAMILY_NV4` with GFX IP minor version 0, by the kernel's
  external revision ID (`ac_gpu_info.c:766-770`; ranges in
  `src/amd/addrlib/src/amdgpu_asic_addr.h:120-121`). The PCI revision is a different value.
- **Firmware:**
  - linux-firmware 20261124 has two GFX12 sets: `amdgpu/gc_12_0_0_*.bin` and
    `amdgpu/gc_12_0_1_*.bin`;
  - beside them are `psp_14_0_2`/`14_0_3`, `smu_14_0_2`/`14_0_3`, `sdma_7_0_0`/`7_0_1`,
    `dcn_4_0_1` and `vcn_5_0_0` (listing of `linux-firmware-20261124/amdgpu/`);
  - Linux declares both GC sets (`gfx_v12_0.c:73-83`).

  Which set this card loads follows from its IP versions.

### 1.3 Not known yet

- **The IP versions** (GC, PSP, SMU, SDMA, VCN, DCN, and the rest). Mesa's comment makes
  the RX 9060 a `GFX1200`. Neither the mapping from `GFX1200` to a GC version, nor the
  card's discovery table, has been read. Ways to read them:
  - under Linux, from the `ip_discovery/die/…` directory amdgpu creates under the PCI device
    in sysfs (`amdgpu_discovery.c:1439-1449`). That needs the machine's other OS, and
    possibly root;
  - under RenkuOS, from the discovery table at the end of VRAM, through BAR0. That needs a
    probe, which is not written.
- **The chip's name.** The other OS's `lspci` calls it "Navi 44". That comes from the PCI ID
  database there, which is not a pinned source.
- **Which Linux and Mesa releases first supported it.** Not looked up yet. The clones are
  shallow, so this needs history.
- **MSI or MSI-X.** The card lists only MSI (§1.1). Which one amdgpu uses on it is not read
  yet.

## 2. to 5. To come

- the firmware blocks and their start-up order (amdgpu's IP-block list for these IP
  versions);
- drm-kmod and LinuxKPI;
- OpenBSD;
- idumych's design and RDNA 4.

## Licences of the sources drawn on

- **Linux amdgpu:** the MIT permission notice (`amdgpu_drv.c` header).
- **libdrm:** MIT. `amdgpu.ids` is data from AMD, as shipped in libdrm.
- **Mesa `src/amd/common`:** MIT.
- **linux-firmware's amdgpu files:** "Redistributable. See LICENSE.amdgpu for details",
  `SPDX-License-Identifier: LicenseRef-LICENSE.amdgpu`
  (`linux-firmware-20261124/WHENCE:2267`, `:3012-3013`). The licence file,
  `LICENSES/LICENSE.amdgpu`, is checked out since 2026-12-04 but not read yet.
