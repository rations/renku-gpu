# R3. AMD, the kernel side: amdgpu on the RX 9060 XT

**Question** (research plan §4, R3): what amdgpu does for the RX 9060 XT (IP versions,
firmware, start-up order, first supporting releases); how FreeBSD and OpenBSD carry amdgpu;
how far idumych's design could go.

**Status: first pass written 2026-12-04.** From sources, and from Linux 7.1.8 on the card:
its IP discovery table (§1.3), and its kernel log and loaded firmware versions (§1.4).
Probe P1 (§8), the Linux interface amdgpu uses, was added the same day, from a build of
Linux 7.3.

## 0. Answers in short

- **IP versions, read off the card:** GC 12.0.0, SDMA 7.0.0 (two), PSP (MP0) and SMU (MP1)
  14.0.2, display (DMU) 4.1.0, which Linux treats as DCN 4.0.1, VCN 5.0.0, IH 7.0.0, MMHUB
  4.1.0, NBIF 6.3.1, HDP 7.0.0 (§1.3). They match Linux's documentation table (§2.1).
- **Start-up:** common (soc24), GMC 12, IH 7, PSP 14, SMU 14, display, GFX 12, SDMA 7,
  VCN/JPEG 5, MES 12 (§2.2), as Linux's log on the card shows (§1.4). The PSP loads the other blocks' firmware, and MES maps even the
  kernel's own queues.
- **Firmware:** 15 files are declared for these versions, 4.4 MB, all in linux-firmware
  20261124. With Linux's default settings, 12 of them are loaded (§2.3), and Linux 7.1.8 on
  the card reported a version for each (§1.4). Their licence allows redistribution in binary
  form, with no limit on the operating system.
- **First releases:** Mesa 25.0.0 (2025-02-19) has "initial GFX12 (RDNA4) support on RADV".
  The first Linux release is not known yet (§2.5).
- **FreeBSD:** drm-kmod's newest tag carries Linux 6.14's amdgpu, which builds every block
  this card needs. FreeBSD 15 installs drm-kmod 6.12.110 by default. The port is LinuxKPI
  (about 71,000 lines) plus 54 `#ifdef __FreeBSD__` lines in amdgpu (§3).
- **OpenBSD:** its amdgpu has the RDNA 4 blocks too, at the same interface version as Linux
  7.3 (§4).
- **Probe P1 (§8):** amdgpu, with its display code, and the DRM modules it loads call about
  735 core-kernel symbols and include 231 kernel headers directly. OpenBSD's layer has 211 of
  those headers. The code carried unchanged is about 1 million lines. The display code needs
  kernel floating point.
- **idumych's radeon_hd:** its render node and Mesa layer could carry over. Its hardware
  layer is GFX8 APU code, and every block of it would be new for RDNA 4 (§5).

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

### 1.3 The IP discovery table, read on the hardware

Read on 2026-12-04 under Linux 7.1.8, booted on the same machine, with
`tools/amd-ip-discovery.sh`. That reads amdgpu's `ip_discovery` files in sysfs, without
root (§6). One boot, one reading. amdgpu was loaded and drove the card's display outputs.

- **Device `0000:2d:00.0`, `1002:7590`, revision `c0`,** as RenkuOS saw it (§1.1).
- **One die, and every block reports `harvest` 0x0.**
- **Linux 7.1 also names the directories.** Next to the numeric ones (`die/0/11/0`) there
  are named ones (`die/0/GC/0`), with the same values.

| Block (Linux's name) | hw_id | Version | Instances | What it is |
|---|---|---|---|---|
| GC | 11 | 12.0.0 | 1 | graphics and compute |
| SDMA0, SDMA1 | 42, 43 | 7.0.0 | 1 each | DMA engines |
| MP0 | 255 | 14.0.2 | 1 | the PSP |
| MP1 | 1 | 14.0.2 | 1 | the SMU |
| DMU | 271 | 4.1.0 | 1 | display (DCN) |
| UVD (also VCN) | 12 | 5.0.0 | 1 | video |
| OSSSYS | 40 | 7.0.0 | 1 | the interrupt handler (IH) |
| MMHUB | 34 | 4.1.0 | 1 | memory hub |
| ATHUB | 35 | 4.1.0 | 1 | |
| HDP | 41 | 7.0.0 | 1 | host data path |
| NBIF | 108 | 6.3.1 | 1 | the PCIe bus interface |
| SMUIO | 4 | 14.0.2 | 1 | |
| LSDMA | 91 | 7.0.0 | 1 | |
| DF | 46 | 4.15.0 | 1 | data fabric |
| UMC | 150 | 8.14.0 | 4 | memory controllers |
| CLKA | 6 | 14.0.2 | 9 | clocks |
| THM, FUSE | 3, 5 | 14.0.2 | 1 each | |
| PWR | 10 | 9.0.0 | 1 | |
| PCIE | 70 | 6.1.0 | 1 | |
| SYSTEMHUB | 128 | 2.3.0 | 1 | |
| DBGU_NBIO, DFX, DFX_DAP | 36, 37, 49 | 3.0.0, 5.0.0, 2.0.0 | 1 each | debug |
| DIO, DAZ | 272, 274 | 127.127.63 | 1 each | |
| no name in Linux 7.3 | 273, 282, 286, 293 | 1.0.3, 14.0.2, 5.0.0, 1.0.0 | 1 each | |

- The hw_id numbers are Linux's (`linux-7.3/drivers/gpu/drm/amd/include/soc15_hw_ip.h:25-105`).
  273, 282, 286 and 293 have no define there.
- "What it is" is filled in only where this note uses the block.
- The 127.127.63 entries look like placeholders. What they mean was not read.

### 1.4 What Linux did on the card

The same boot as §1.3: the kernel log's amdgpu lines (saved by the person at the machine, who
has root there), and amdgpu's `fw_version` files in sysfs, read without root
(`amdgpu_ucode.c:777-802`, group `fw_version`, `:836`). One boot.

- **The blocks, in this order:** soc24_common, gmc_v12_0, ih_v7_0, psp, smu, dm, gfx_v12_0,
  sdma_v7_0, vcn_v5_0_0, jpeg_v5_0_0, mes_v12_0. That is §2.2's order, read from the source.
- **The VBIOS came from ACPI's VFCT table.** For a discrete card, amdgpu tries ACPI's ATRM
  method, then the VFCT table, then the VRAM BAR, then the ROM BAR or the platform, then
  the ROM (`amdgpu_bios.c:521-566`). VBIOS 113-44TC6SHB1-P03, dated 2025/04/01.
- **Memory:** 16,304 MiB of GDDR6, 128 bits wide, all visible through a 16,384 MiB BAR. A
  512 MiB GART. A 4-level GPU page table, 9-bit blocks and fragments.
- **Graphics:** 2 shader engines, 2 shader arrays each, 8 CUs per array: 32 CUs.
- **Rings set up:** one graphics, four compute, two SDMA, one VCN and one JPEG.
- **The PSP loaded the display firmware too** ("Loading DMUB firmware via PSP").
- **Optional PSP parts were missing,** without error: the RAS, RAP and secure display TAs.
- **The SMU's interface version differs from the driver's:** driver 0x2e, firmware 0x33.
  amdgpu went on, and "SMU is initialized successfully!".
- **Display:** "Display Core v3.2.378 initialized on DCN 4.0.1". Two "REG_WAIT timeout …
  optc401_disable_crtc" warnings came while amdgpu took over the outputs. The console then
  moved to amdgpu's framebuffer. Nobody checked the screen during this reading.
- **amdgpu reported KMS 3.64.0**, as Linux 7.3's source does (§3). Start-up took about 0.8 s
  of the log, of which the PSP's firmware loading was about 0.23 s.

**The firmware versions loaded,** against the `ucode_version` field of each file's
`common_firmware_header` (`amdgpu_ucode.h:30-41`):

| sysfs file | Loaded | The machine's file | linux-firmware 20261124 |
|---|---|---|---|
| `sos_fw_version` | 0x003b0f0d | same | same |
| `smc_fw_version` | 0x00664700 (102.71.0) | same | same |
| `imu_fw_version` | 0x0c2c2500 | same | same |
| `rlc_fw_version` | 0x00bde160 | same | same |
| `sdma_fw_version`, `sdma2_fw_version` | 0x00798e96 | same | same |
| `me_fw_version` | 0x00000c12 | same | 0x00000c26 |
| `pfp_fw_version` | 0x00000c76 | same | 0x00000c94 |
| `mec_fw_version` | 0x00000d7a | same | 0x00000da2 |
| `vcn_fw_version` | 0x0910c01a | same | 0x0910d021 |
| `dmcub_fw_version` | 0x0a004b00 | same | 0x0a001400 |
| `mes_fw_version`, `mes_kiq_fw_version` | 0x00000093 | not in this header field | |
| `asd_fw_version` | 0x21000118 | not in this header field | |

- So the machine loaded the files its own Linux installed, from a firmware package dated
  2026-09-16. They are not the pinned files. linux-firmware 20261124 has newer ME, PFP, MEC,
  VCN and display firmware, and the same for the rest.
- Every file group of §2.3 marked "loaded by default" shows a version. `toc`, `mes` and
  `mes1` have no sysfs entry, so this doesn't show whether they were loaded. Whether MES came
  from `uni_mes.bin` was not checked: its version is in the MES header, which wasn't read.
- The display firmware's comparison is odd: the pinned file's version is lower, though the
  release is later. Not looked into.
- debugfs's `amdgpu_firmware_info` was not read: debugfs is not mounted on that system.

### 1.5 Not known yet

- **The chip's name.** The other OS's `lspci` calls it "Navi 44". That comes from the PCI ID
  database there, which is not a pinned source.
- **The first Linux release that supported it** (§2.5). Mesa's is known: 25.0.0.

## 2. What amdgpu does on this card

From Linux 7.3, `drivers/gpu/drm/amd/amdgpu/` unless another path is given.

### 2.1 The IP versions, from Linux's table

Linux's documentation lists the RX 9060 XT
(`Documentation/gpu/amdgpu/dgpu-asic-info-table.csv:30`, columns from `:1`):

| Block | What it is | Version |
|---|---|---|
| GC | graphics and compute | 12.0.0 |
| SDMA | DMA engines | 7.0.0 |
| MP0 | the PSP, the security processor that loads firmware | 14.0.2 |
| MP1 | the SMU, power management | 14.0.2 |
| DCN | display | 4.0.1 |
| VCN | video decode and encode | 5.0.0 |

The RX 9070 (XT) is the other RDNA 4 card listed: GC 12.0.1, SDMA 7.0.1, MP0 and MP1 14.0.3,
the same DCN and VCN (`:29`).

- **The card agrees** (§1.3): GC, SDMA, MP0, MP1 and VCN match.
- **The card reports its display as 4.1.0.** Linux records a DCN 4.1.0 as 4.0.1
  (`amdgpu_discovery.c:2684`, `:2689-2690`), which is the table's value.
- **The blocks the table leaves out** come from the card (§1.3). They choose code too:
  - IH 7.0.0: `ih_v7_0` (`amdgpu_discovery.c:2488-2490`);
  - MMHUB 4.1.0: `mmhub_v4_1_0` (`gmc_v12_0.c:606-608`);
  - NBIF 6.3.1: `nbif_v6_3_1` (`amdgpu_discovery.c:3502-3505`);
  - HDP 7.0.0: `hdp_v7_0` (`:3547`);
  - DF 4.15.0: `df_v4_15` (`:3572-3574`);
  - SMUIO 14.0.2: `smuio_v14_0_2` (`:3622-3623`);
  - LSDMA 7.0.0: `lsdma_v7_0` (`:3645`).

### 2.2 The blocks, and the order they start in

`amdgpu_discovery_set_ip_blocks` adds the blocks in this order (`amdgpu_discovery.c:3654-3733`,
outside SR-IOV); amdgpu then starts them in that order. For these versions:

| # | Block | Linux code | Chosen at |
|---|---|---|---|
| 1 | common | `soc24` | `amdgpu_discovery.c:2377-2379` |
| 2 | memory controller | `gmc_v12_0` | `:2440-2443` |
| 3 | interrupt handler | `ih_v7_0` (IH 7.0.0) | `:2488-2490` |
| 4 | PSP | `psp_v14_0` | `:2552-2555` |
| 5 | SMU | `smu_v14_0` | `:2620-2626` |
| 6 | display | `dm` | `:2684-2695` |
| 7 | GFX | `gfx_v12_0` | `:2772-2774` |
| 8 | SDMA | `sdma_v7_0` | `:2833-2835` |
| 9 | video | `vcn_v5_0_0` and `jpeg_v5_0_0` | `:2948-2951` |
| 10 | MES, the hardware queue scheduler | `mes_v12_0` | `:2994-3001` |

The family is `AMDGPU_FAMILY_GC_12_0_0` (`:3407`). No RAS, VPE, UMSCH or ISP block applies
(`:2850-2862`, `:3031-3066`; the ISP list is under `CONFIG_DRM_AMD_ISP`, `:3069-3070`).

What this means for a driver:

- **The PSP loads the firmware.** Without a module parameter, `amdgpu_fw_load_type` is -1
  (`amdgpu_drv.c:164`), which gives `AMDGPU_FW_LOAD_PSP` for every chip not listed by name
  (`amdgpu_ucode.c:591-597`). So the PSP must start before the SMU and the engines, and it
  takes the other blocks' images. The PSP itself boots from the SOS and TA images
  (`psp_v14_0.c:72-75`).
- **MES is needed even for the kernel's own rings.** On GC 12, `mes_v12_0` turns on MES and
  MES-owned KIQ (`amdgpu_discovery.c:2997-2998`) and sets `enable_legacy_queue_map`
  (`mes_v12_0.c:1827`). The kernel's graphics queues are then mapped by asking MES
  (`amdgpu_gfx.c:812-825`), not by writing ring registers directly.
- **The SMU is a dGPU SMU** (`smu_v14_0`, with `smu_v14_0_2_ppt.c`), not the APU SMU 8 that
  idumych's driver uses (§5).

Sizes of the Linux code for these blocks, in lines:

| File | Lines |
|---|---|
| `gfx_v12_0.c` | 5,664 |
| `amdgpu_psp.c` (common PSP code) | 5,075 |
| `mes_v12_0.c` | 2,157 |
| `sdma_v7_0.c` | 1,830 |
| `gmc_v12_0.c` | 1,175 |
| `ih_v7_0.c` | 875 |
| `psp_v14_0.c` | 705 |
| `mmhub_v4_1_0.c` | 644 |
| `soc24.c` | 589 |
| `gfxhub_v12_0.c` | 519 |
| `imu_v12_0.c` | 407 |
| `pm/swsmu/amdgpu_smu.c`, `smu14/smu_v14_0.c`, `smu14/smu_v14_0_2_ppt.c` | 9,051 |

That is about 29,000 lines before the shared amdgpu core, display and video. They are counted
with `wc -l`, including comments.

### 2.3 Firmware

Declared with `MODULE_FIRMWARE` for these IP versions, and present in
`linux-firmware-20261124/amdgpu/`:

| File | Bytes | Declared at | Loaded by default |
|---|---|---|---|
| `psp_14_0_2_sos.bin` | 421,216 | `psp_v14_0.c:34` | yes |
| `psp_14_0_2_ta.bin` | 278,764 | `psp_v14_0.c:35` | yes |
| `smu_14_0_2.bin` | 333,236 | `pm/swsmu/smu14/smu_v14_0.c:63` | yes |
| `gc_12_0_0_pfp.bin` | 159,616 | `gfx_v12_0.c:73` | yes |
| `gc_12_0_0_me.bin` | 267,568 | `gfx_v12_0.c:74` | yes |
| `gc_12_0_0_mec.bin` | 259,584 | `gfx_v12_0.c:75` | yes |
| `gc_12_0_0_rlc.bin` | 150,704 | `gfx_v12_0.c:76` | yes |
| `gc_12_0_0_toc.bin` | 2,048 | `gfx_v12_0.c:77` | no: only for RLC backdoor loading (`gfx_v12_0.c:652-653`) |
| `gc_12_0_0_imu.bin` | 132,352 | `imu_v12_0.c:35` | yes |
| `gc_12_0_0_uni_mes.bin` | 299,408 | `mes_v12_0.c:38` | yes: `amdgpu_uni_mes` is 1 (`amdgpu_drv.c:227`; `amdgpu_mes.c:780-782`) |
| `gc_12_0_0_mes.bin` | 636,048 | `mes_v12_0.c:36` | no: only without unified MES (`amdgpu_mes.c:789-792`) |
| `gc_12_0_0_mes1.bin` | 609,840 | `mes_v12_0.c:37` | no, as above |
| `sdma_7_0_0.bin` | 47,872 | `sdma_v7_0.c:48` | yes |
| `vcn_5_0_0.bin` | 440,400 | `amdgpu_vcn.c:65`, `:94` | yes |
| `dcn_4_0_1_dmcub.bin` | 368,288 | `display/amdgpu_dm/amdgpu_dm_dmub.h:62`; `amdgpu_dm_dmub.c:63` | yes |

- 15 files, 4,406,944 bytes; the 12 loaded by default are 3,158,960 bytes.
- **"Loaded by default" is from reading the code,** with Linux's default module parameters.
  On the card, Linux 7.1.8 had these defaults, and every file group marked "yes" reported a
  version (§1.4).
- `gfx_v12_0.c:626-633` loads `gc_12_0_0_rlc_kicker.bin` instead of `rlc.bin` on "kicker"
  parts. linux-firmware has no such file for 12.0.0, and when a card counts as one was not
  read.
- **Licence:** `LICENSES/LICENSE.amdgpu` allows anyone to "install, reproduce, copy and
  distribute copies, in binary form only", with no licence fee (`:3-7`). Conditions: no
  reverse engineering, decompiling or disassembly (`:9-10`); the copyright notice,
  permission notice and disclaimers go with it (`:12-15`). Unlike NVIDIA's (R2 §4), it does
  not limit which operating system. This is a reading of the text, not legal advice.

### 2.4 Interrupts

amdgpu asks for exactly one vector, of any type (`PCI_IRQ_ALL_TYPES`), unless MSI is turned
off (`amdgpu_irq.c:315-321`). This card lists MSI and no MSI-X (§1.1), so it would get one
MSI vector. R4 covers what RenkuOS offers for MSI.

### 2.5 First supporting releases

- **Mesa 25.0.0**, released 2025-02-19 (`mesa-26.3.1/docs/relnotes/25.0.0.rst:1`), lists
  "initial GFX12 (RDNA4) support on RADV" among its new features (`:70`). RenkuOS's Mesa,
  26.3.1, is later.
- **Linux: not known yet.** The linux-7.3 clone is shallow, so its history can't be read.
  Two facts bound it: drm-kmod's Linux 6.14 import has all the blocks (§3), and FreeBSD's
  6.12 port's support was not read. Finding it needs a clone with history, or the tags of
  `amdgpu_discovery.c`.

## 3. amdgpu on FreeBSD: drm-kmod and LinuxKPI

- **drm-kmod's newest tag, `drm_v6.14`, carries Linux 6.14's DRM.** Its LinuxKPI version is
  61400 (`drm-kmod-6.14/linuxkpi_version.mk:7`). Its amdgpu reports KMS interface 3.61
  (`drivers/gpu/drm/amd/amdgpu/amdgpu_drv.c:131-132`); Linux 7.3's reports 3.64.
- **It builds every block this card needs** (`amd/amdgpu/Makefile`):
  - `gfx_v12_0.c` (`:435`), `gmc_v12_0.c` (`:451`), `ih_v7_0.c` (`:462`), `imu_v12_0.c`
    (`:465`), `jpeg_v5_0_0.c` (`:475`), `mes_v12_0.c` (`:484`), `psp_v14_0.c` (`:518`),
    `sdma_v7_0.c` (`:527`), `soc24.c` (`:535`), `vcn_v5_0_0.c` (`:568`);
  - `smu_v14_0.c` and `smu_v14_0_2_ppt.c` (`:1233-1235`);
  - DCN 4.0.1's display code, `display/dc/*/dcn401` (`:112`, and others).

  Its `amdgpu_discovery.c` handles GC 12.0.0, PSP 14.0.2 and DCN 4.1.0 as Linux 7.3 does
  (`:1869`, `:2030`, `:2140-2142`; first lines of each case). It was not built or run here.
- **What FreeBSD actually installs is older.** The `graphics/drm-kmod` metaport picks
  `drm-612-kmod` on FreeBSD 15 amd64 from `OSVERSION` 1500509 (`freebsd-ports`,
  `graphics/drm-kmod/Makefile:18-19`). That is tag `drm_v6.12.110_1`
  (`graphics/drm-612-kmod/Makefile.version:4-5`). `drm-latest-kmod` is `drm_v6.12.85_3`
  (`graphics/drm-latest-kmod/Makefile.version:4-5`). Whether 6.12 supports this card was not
  read.
- **How big the port is:**

  | Part | Lines (`.c` and `.h`) |
  |---|---|
  | LinuxKPI in FreeBSD 15.1.0 (`sys/compat/linuxkpi`) | 70,855 |
  | drm-kmod's own `linuxkpi` additions | 2,773 |
  | drm-kmod `drivers/gpu/drm/amd/amdgpu` | 337,047 |
  | drm-kmod `amd/display` | 529,511 |
  | drm-kmod `amd/pm` | 174,487 |
  | drm-kmod `amd/include` (mostly register headers) | 4,718,180 |
  | drm-kmod DRM core (`drivers/gpu/drm/*.[ch]`) | 70,784 |
  | drm-kmod `ttm` | 6,222 |

  - FreeBSD's changes inside amdgpu are small: 54 `__FreeBSD__` lines in 28 files under
    `drivers/gpu/drm/amd`, and 309 in all of drm-kmod's `drivers/gpu/drm`.
  - drm-kmod leaves out amdkfd, the compute (ROCm) interface: 277 lines there against
    Linux's full directory.
  - For comparison, Linux 7.3: `amd/amdgpu` 383,524, `amd/display` 686,582, `amd/pm` 186,150,
    `amd/include` 5,190,951, `ttm` 11,618.
- **Firmware:**
  - FreeBSD packages each firmware file as a kernel module. `gpu-firmware-amd-kmod` has a
    flavour per IP version, including `gc_12_0_0`, `psp_14_0_2`, `sdma_7_0_0`, `smu_14_0_2`,
    `vcn_5_0_0` and `dcn_4_0_1` (`graphics/gpu-firmware-amd-kmod/Makefile:35-131`), with
    modules such as `amdgpu_gc_12_0_0_imu_bin.ko` (`pkg-plist:178-186`). They come from
    FreeBSD's `drm-kmod-firmware` repository, tag 20260519 (`Makefile:149-151`).
  - LinuxKPI's `request_firmware` asks `firmware_get` for the name as given, then the part
    after the last `/`, then with `/`, `.` and `-` turned into `_`
    (`freebsd-src-15.1.0/sys/compat/linuxkpi/common/src/linux_firmware.c:86-121`).

## 4. amdgpu on OpenBSD

- **OpenBSD's drm has the RDNA 4 blocks.** `files.drm` builds `gfx_v12_0.c` (`:740`),
  `psp_v14_0.c` (`:822`), `sdma_v7_0.c` (`:832`), `soc24.c` (`:845`), `vcn_v5_0_0.c`
  (`:868`) and the `dcn401` display code (`:985` and on), all under
  `openbsd-src/sys/dev/pci/drm/`.
- **Its amdgpu reports KMS interface 3.64,** the same as Linux 7.3
  (`amd/amdgpu/amdgpu_drv.c:130-131`). Which Linux release it came from isn't recorded in the
  tree: `include/linux/version.h` is empty, and the clone has no history.
- **It matches this card as Linux does.** The PCI table ends with the same catch-all class
  entries (`amdgpu_drv.c:2208-2220`). OpenBSD's match function accepts a catch-all entry only
  for display class VGA or "misc" (`:3344-3355`).
- **Its compatibility code is smaller than LinuxKPI:** `drm_linux.c` (4,186 lines) and
  `include/` (461 headers, 64,437 lines). In `amd/`, OpenBSD marks its changes with
  `__linux__` (122 lines), `notyet` (173) and `__OpenBSD__` (6).
- **Firmware:** `request_firmware` calls OpenBSD's `loadfirmware()` with the Linux name
  (`include/linux/firmware.h:22-28`). How the files are installed (OpenBSD's `fw_update`) is
  outside this clone.

## 5. idumych's design and RDNA 4

idumych's radeon_hd work (RenkuOS/Source #739–#749, merged; R4 §11) drives a GFX8 APU,
Stoney Ridge. From `idumych-radeon-gfx8`:

- **Two layers.**
  - The render node, `/dev/gpu/radeon_hd/<n>`: one client per open file descriptor, freed
    on close. It has 16 operations, 7 of them debug ones
    (`headers/private/graphics/radeon_hd/radeon_gpu.h:47-66`): buffer objects, CPU mapping,
    GPU VA map and unmap, command submission, waits, queries. It is
    `render_node.cpp` (2,642 lines).
  - The hardware layer, `gfx8/`: `Gmc`, `GpuVm`, `IhRing`, `GfxRing`, `Smu8`, `Engine`,
    `Fence`. 6,935 lines, plus 2,804 lines of register and firmware headers taken from Linux
    v6.12 (`gfx8/amd/README:1-2`).
- **The two layers are joined directly, without an interface between them.** The render
  node includes `gfx8/Engine.h` (`render_node.cpp:52`), holds a `gfx8::Engine*` and a
  `gfx8::GpuVm*` (`:102`, `:184`), creates the engine (`:549`) and each client's address
  space (`:1170-1185`).
- **It assumes an APU's memory.** "VRAM" is the carve-out of system memory. The first 32 MiB
  stay with the display, and the last 2 MiB hold the engine's firmware and rings
  (`radeon_gpu.h:28-37`). The RX 9060 XT has 16 GiB of its own VRAM behind a 16 GiB BAR
  (§1.1).
- **Firmware:** it reads files from `data/firmware/amdgpu` under the system, the system's
  non-packaged and the user's non-packaged folders
  (`src/add-ons/kernel/drivers/graphics/radeon_hd/gfx8/Gpu.cpp:214-216`). On Stoney the SMU
  loads them (`GfxRing.cpp:30`).
- **The Mesa side:** idumych's Mesa reimplements `ac_drm_*`, the layer RADV and radeonsi
  share, over the render node (R1 §3.1).

What carries over to RDNA 4, and what doesn't, as far as the sources show:

| Part | For RDNA 4 |
|---|---|
| The render node's shape: a client per fd, freed on close, BOs, per-client VA, submit and wait | carries over; the ioctls would need RDNA 4's needs added (R1) |
| `ac_drm_*` over the render node (Mesa) | carries over in principle. RADV on it was not tried (R1) |
| `Smu8` (APU SMU loading firmware) | replaced by PSP 14 loading and SMU 14 power management (§2.2) |
| `Gmc`, `GpuVm` (GMC 8.1, carve-out VRAM) | replaced by GMC 12 with GFXHUB 12 and MMHUB 4.x, and real VRAM |
| `IhRing` (OSS 3.0) | replaced by IH 7 |
| `GfxRing` (rings written directly) | replaced by GFX 12 with MES mapping the queues (§2.2) |
| SDMA, video, display | not in radeon_hd's GFX8 work; SDMA 7 would be new |

So the render node and the Mesa layer are a starting point for the interface, and the
hardware layer would be written again for RDNA 4. That needs a split between the render node
and the hardware code that the current code doesn't have. How the design should go is for R5
and R7.

## 6. Reading the card on the hardware

- **Under Linux, without root (done, §1.3).** amdgpu publishes the discovery table under the
  PCI device: `ip_discovery/die/<die>/<hw_id>/<instance>/` (`amdgpu_discovery.c:1440`,
  `:1449`, `:1388`, `:1269`). Each instance has read-only files `hw_id`, `num_instance`,
  `major`, `minor`, `revision`, `harvest`, `num_base_addresses` and `base_addr`
  (`:1025-1033`; `__ATTR_RO`). `tools/amd-ip-discovery.sh <host>` prints them over ssh.
- **Under Linux, the kernel log (done, §1.4)** needs root there, so the person at the machine
  saves it. The loaded firmware versions are in sysfs, readable without root (§1.4); debugfs's
  `amdgpu_firmware_info` has more, but needs root and a mounted debugfs.
- **Under RenkuOS (not done):** read the discovery table from the top of VRAM through BAR0
  (`amdgpu_discovery.c:323`; `DISCOVERY_TMR_OFFSET`, `amdgpu_discovery.h:30`). This needs a
  probe that maps BAR0, which is not written.

  *Correction (2026-12-04, [M0 note](../design/M0-shared-core.md) §8):* on bare metal
  amdgpu reads the table through the `MM_INDEX`/`MM_DATA` registers in BAR5, not through
  BAR0, which it uses this early only for an SR-IOV virtual function
  (`amdgpu_device.c:774-775`, `:880-893`, `:717-752`). Probe P2 does the same.

### 6.1 Probe P2: the table read under RenkuOS (done, 2026-12-04)

- **What ran:** `probes/p2-ip-discovery` (commit `6e82aaa`, design in the
  [M0 note](../design/M0-shared-core.md) §8), built on RenkuOS hrev60072+1745 and installed as
  a non-packaged legacy driver on the RX 9060 XT machine running that nightly. It ran six
  times over two boots. In the first boot it ran three times: on install, on devfs's reload,
  and after copying the file again. In the second boot it ran three more times, 20 seconds
  apart, with a person watching the screen. After each boot's runs it was removed.
- **What was seen, the same each run:**
  - `reserve_device` succeeded: no RenkuOS driver holds the card. Memory decoding was on.
    BAR5 is a 32-bit memory BAR of 512 KiB.
  - `C2PMSG_33` had bit 31 set on the first read.
  - `RCC_CONFIG_MEMSIZE` reads 16304 MiB. The table's signature was at the default offset,
    64 KiB below that (`0x3faff0000`), so the `DRIVER_SCRATCH` fallback wasn't needed.
  - The binary: version 1.3, 1444 bytes of the 10 KiB read. Its checksum, and the signature
    and checksum of the IP discovery, GC, harvest and VCN tables, were all correct. The MALL
    table is present; amdgpu doesn't check it. The same bytes each run (FNV-1a `0xe9656deb`).
  - The IP discovery table: version 3, one die, 42 entries, 32-bit base addresses.
  - **All 42 entries match §1.3**, read under Linux: the same hw_ids, versions and instance
    numbers (compared by script).
  - The harvest table has no entries. VCN's entry (hw_id 12) has variant 2 in the nibble
    byte that table version 3 uses for sub-revision and variant (`include/discovery.h:123-139`).
    Linux's sysfs `harvest` (§1.3) is worked out from driver state instead
    (`amdgpu_discovery.c:1189-1222`), so the two aren't compared.
  - No panic or error in the syslog. The machine stayed up, and ssh and Wi-Fi kept working.
- **Seen by:** the agent, over ssh, in the syslog, for all six runs. In the second boot a
  person watched the machine's screen during the three runs and saw no change on it.
- **What this settles:** RenkuOS's PCI and mapping calls are enough to reach the card's
  registers and VRAM the way amdgpu does before it sets up its aperture. The IP versions in
  §2.1 hold for this card under RenkuOS too.

## 7. Not verified

- **The IP discovery table** was read once, under Linux 7.1.8, not 7.3 (§1.3). The meaning of
  hw_ids 273, 282, 286 and 293, and of the 127.127.63 versions, was not read.
- **Whether MES was loaded from `uni_mes.bin`,** and whether `toc` was loaded (§1.4).
- **The SMU interface mismatch** (driver 0x2e, firmware 0x33) and the display `REG_WAIT`
  warnings: seen once, not looked into (§1.4).
- **The first Linux release** to support it (§2.5), and whether FreeBSD's default
  drm-612-kmod does.
- **drm-kmod and OpenBSD on this card:** read, not built or run.
- **Whether the display stays up** when a RenkuOS driver starts the PSP and SMU on a card
  whose screen is the firmware's framebuffer. Not read.
- **Whether RADV runs on idumych's `ac_drm_*` layer** (R1).

## 8. Probe P1: what amdgpu takes from the rest of Linux (2026-12-04)

**Question** (ARCHITECTURE.md §10.1, P1): how much of the Linux kernel do amdgpu, built with
its display code, and the DRM modules it loads use? How much of that do the BSD layers
already provide? This decides whether K1's layer is the size the BSDs suggest
(ARCHITECTURE.md §2.3). Display is part of the goal, so the driver is measured as it will be
built: with its display code.

### 8.1 What was built

- **Source:** Linux v7.3, commit c03c1a145, the same tag as `linux-7.3`. The build used a
  full clone outside the reference directory, because the reference clone is sparse and
  blobless (SOURCES.md). GCC 14.2.0, x86_64.
- **Configuration:** from `x86_64_defconfig`, which builds DRM, i915 and virtio-gpu into
  the kernel (`linux-7.3/arch/x86/configs/x86_64_defconfig:193-195`), changed as follows.
  - Built as modules: DRM and amdgpu (`DRM=m`, `DRM_AMDGPU=m`).
  - Turned on:
    - the display code (`DRM_AMD_DC=y`, `DRM_AMD_DC_FP=y`);
    - user pointers (`DRM_AMDGPU_USERPTR`, which selects `HMM_MIRROR` and `MMU_NOTIFIER`,
      `drivers/gpu/drm/amd/amdgpu/Kconfig:75-79`).
  - Turned off:
    - the SI and CIK families, ACP and ISP;
    - KFD (`HSA_AMD`), the compute interface, which RADV doesn't use;
    - i915, virtio-gpu and debug info.

  Debian 13's kernel also turns on user pointers, DC and DC_FP.
- **Result:** `make vmlinux modules` built with no warnings, in 2 min 25 s on 20 threads.
  Built only: nothing was loaded or run.
- **A second build without the display code was also made,** as the probe was first
  planned. Its lists are in the captures. It isn't a design option (ARCHITECTURE.md §1), so
  it is not compared here.
- **How it was measured:**
  - the modules amdgpu loads: `modinfo -F depends`, followed transitively;
  - what each module calls outside itself: `nm -u`, with the provider taken from
    `Module.symvers`;
  - where a core-kernel symbol comes from: its `EXPORT_SYMBOL*` line in the tree;
  - the headers read: from each object's `.o.cmd` file;
  - the kernel headers included directly: the `#include <...>` lines in the modules' `.c`
    files and in every DRM and amdgpu header they read.

  The scripts and raw lists are kept locally, not tracked: `captures/2026-12-04-p1/`.

### 8.2 What comes along with amdgpu

The modules amdgpu loads, with the lines of the `.c` files each one builds (headers not
counted):

| Module | Files | Lines | Code size |
|---|---|---|---|
| `amdgpu`, with its display code | 955 | 923,868 | 11.7 MB |
| `drm` (the DRM core, with atomic KMS and vblank) | 49 | 51,585 | 518 KB |
| `drm_display_helper` (DP, HDMI, DSC, HDCP) | 9 | 14,440 | 143 KB |
| `drm_kms_helper` | 17 | 12,512 | 123 KB |
| `ttm` | 13 | 7,628 | 70 KB |
| `cec` (HDMI CEC) | 4 | 3,852 | 46 KB |
| `gpu-sched` | 4 | 2,682 | 34 KB |
| small helpers: `drm_exec`, `drm_suballoc_helper`, `drm_ttm_helper`, `drm_buddy`, two panel-quirk modules, `amdxcp`, `i2c-algo-bit` | 8 | 2,732 | |
| **Total besides amdgpu** | | **95,431** | |

- **Of amdgpu's 955 files, 574 (510,061 lines) are the display code.**
- **Shared GPU code built into the kernel,** which amdgpu and DRM call:
  - the fence and buffer-sharing core in `drivers/dma-buf`: `dma-fence.c` 1,221 lines,
    `dma-resv.c` 818, `dma-buf.c` 1,872, `sync_file.c` 407, `dma-fence-chain.c` 288,
    `dma-fence-unwrap.c` 206;
  - the buddy allocator `drivers/gpu/buddy.c`, 1,634 lines;
  - in `drivers/video`: HDMI infoframes, the firmware framebuffer handover
    (`aperture_remove_conflicting_pci_devices`) and backlight.

### 8.3 What they call in the core kernel

- **782 distinct core-kernel symbols.** amdgpu alone calls 557 of them, and the DRM modules
  call the rest. amdgpu also calls 424 functions in the DRM modules.
- **47 of them are build artefacts,** which a RenkuOS build makes differently or leaves out:
  - retpoline thunks, static calls and the stack protector;
  - per-CPU variables;
  - tracepoints and trace-event helpers.

  That leaves about 735 to provide.
- **By where Linux exports them:**

  | Area | Symbols | What |
  |---|---|---|
  | `lib` | 129 | strings, printing, xarray, IDR and radix tree, rbtree, bitmaps, kfifo, scatter lists, kobjects |
  | `mm` | 86 | slab, pages and folios, vmalloc, shmem, shrinkers and list_lru, mmu notifiers and HMM, mempools |
  | `fs` | 74 | sysfs, debugfs, seq_file, character devices, anonymous inodes, file descriptors, eventfd |
  | `drivers/base` | 61 | device model, devres, runtime PM, firmware loading, components |
  | `drivers/dma-buf` | 58 | fences, reservation objects, dma-buf, sync_file |
  | `drivers/pci` | 47 | config space, MSI/MSI-X, ROM, resizable BAR, power states, VGA arbiter |
  | `kernel/locking` | 32 | spinlocks, rwlocks, mutexes, ww_mutexes, rw semaphores |
  | `kernel/time` | 26 | jiffies, ktime, hrtimers, timers, sleeps |
  | `kernel/sched` | 22 | wait queues, completions, `schedule`, `sched_set_fifo` |
  | `arch/x86/kernel` | 21 | per-CPU, CPU identification, kernel FPU, machine check, write-combining MTRRs |
  | `kernel/workqueue.c` | 21 | workqueues and delayed work |
  | `drivers/acpi` | 19 | ACPI methods, tables and notifiers, ACPI video (including `acpi_video_get_edid`) |
  | `drivers/video` | 14 | aperture handover, backlight, HDMI infoframes |
  | `kernel/dma` | 12 | DMA mapping |
  | `arch/x86/mm`, `arch/x86/lib` | 21 | page attributes (WC, UC), `ioremap_wc`, user copies |
  | `kernel/irq`, `kernel/kthread.c`, `kernel/rcu` | 27 | interrupts and an IRQ domain, kernel threads and workers, RCU and SRCU |
  | the rest | under 10 each | trace events, power and suspend, I2C, DMI, `perf`, hwmon, IOMMU, sysrq, module parameters |

- **The heavier services, and who calls them:**
  - **Kernel floating point, which the display code needs.** DC wraps `kernel_fpu_begin`
    and `kernel_fpu_end` in `dc_fpu_begin`/`dc_fpu_end`, with preemption off
    (`amd/display/amdgpu_dm/dc_fpu.c:102`, `:124`). DRM's `__memcpy_ntdqa` uses them too,
    for faster copies out of write-combined memory (`drm_cache.c:249-275`), when the CPU has
    the instruction (`:311`, `:337`). Both BSDs map the calls onto their own kernel's:
    - OpenBSD to `fpu_kernel_enter()`/`fpu_kernel_exit()`
      (`openbsd-src/sys/dev/pci/drm/include/asm/fpu/api.h:16-17`);
    - FreeBSD to `lkpi_kernel_fpu_begin`
      (`freebsd-src-15.1.0/sys/compat/linuxkpi/common/include/asm/fpu/api.h:31-32`,
      `common/src/linux_fpu.c:50`).

    RenkuOS needs the same (P4).
  - **A real-time kernel thread for vblank work** (`drm_vblank_work.c:290`).
  - **Paging buffer contents out:** TTM and DRM back buffers with shmem files
    (`drivers/gpu/drm/ttm/ttm_tt.c:332`, `ttm/ttm_backup.c:224`, `drm_gem.c:195`), and
    TTM's page pool registers a shrinker (`ttm/ttm_pool.c:383`, `:1540`).
  - **User pointers:** `hmm_range_fault` and mmu interval notifiers
    (`amd/amdgpu/amdgpu_hmm.c:135`, `:202`).
  - **File descriptors for DRM objects:** DRM files and sync objects are anonymous files
    (`drm_file.c:1067`, `drm_syncobj.c:673`).
  - **Character devices, for HDMI CEC** (`alloc_chrdev_region` and `cdev_*`, called by
    `cec`).
  - **Optional features that can be stubbed:** amdgpu's perf counters
    (`amdgpu_pmu.c:547`) and its machine-check hook for bad VRAM pages
    (`amdgpu_ras.c:4304`).

### 8.4 The headers, and the BSD layers

- **Headers read:** the objects read 1,068 distinct headers:
  - 529 from `include/linux`;
  - 166 from `arch/x86/include/asm`;
  - 107 from `include/drm`;
  - the rest from `uapi`, `asm-generic`, ACPI and the trace headers.

  Most of these come in indirectly, from Linux's own headers.
- **The ported code includes 231 kernel headers directly.** The ported code is 2,866
  files: the `.c` files and every DRM and amdgpu header they read. These are the headers a
  layer has to supply.
- **How many of them the BSD layers have, by file name:**

  | Layer | Of 231 |
  |---|---|
  | OpenBSD, `sys/dev/pci/drm/include` | 211 |
  | FreeBSD, LinuxKPI and drm-kmod's additions | 170 |
  | At least one of them | 219 |

  Neither has these 12:
  - `asm/mce.h`, `asm/video.h`;
  - `linux/const.h`, `linux/dev_printk.h`, `linux/folio_batch.h`, `linux/hrtimer_types.h`,
    `linux/kfd_sysfs.h`, `linux/list_lru.h`, `linux/mutex_types.h`, `linux/of_graph.h`;
  - `media/cec-pin.h`, `uapi/linux/sched/types.h`.

  Most of these are headers that Linux has split out of larger ones since the release each
  BSD port follows.
- **The same file name doesn't mean the same contents.** OpenBSD's headers hold what its
  own copy of amdgpu needs. That copy also changes some call sites instead (`__linux__` and
  `notyet` blocks, §4). This was not checked function by function.
- **Comparing symbol names doesn't work.** By name, OpenBSD's compatibility files define 315
  of the 782 symbols, and FreeBSD's define 423. But Linux exports internal names that a
  layer provides under the public name, as a macro or an inline function: `__kmalloc_noprof`
  behind `kmalloc`, `_raw_spin_lock` behind `spin_lock`. So these counts understate what the
  layers cover. The lists are kept in the captures only.

### 8.5 Licences of the shared code in the kernel

- **GPL-2.0-only:**
  - `dma-fence.c`, `dma-buf.c`, `sync_file.c`, `dma-fence-chain.c` and
    `dma-fence-unwrap.c` (each `drivers/dma-buf/<file>:1`);
  - `drivers/video/backlight/backlight.c:1`.
- **MIT:**
  - `drivers/dma-buf/dma-resv.c:1`, `drivers/gpu/buddy.c:1` and
    `drivers/video/aperture.c:1`;
  - `drivers/video/hdmi.c` (its permission notice, `:4`);
  - amdgpu's display FPU wrapper (`amd/display/amdgpu_dm/dc_fpu.c:1`).

### 8.6 What P1 says for Decision 1

- **The layer is bounded,** at the size the BSDs suggest: about 735 core-kernel functions
  and variables, and 231 headers. OpenBSD's include directory already has 211 of those
  headers.
- **The real size of K1 is the code carried unchanged:**
  - amdgpu with its display code: 924,000 lines;
  - DRM, KMS, the display helpers, TTM and the scheduler: 95,000 lines;
  - the fence, dma-buf and buddy code: 6,500 lines.
- **Five things need RenkuOS kernel support, not just a wrapper:**
  - kernel floating point, for the display code (P4);
  - a real-time kernel thread, for vblank work;
  - paging buffers out (shmem files, shrinkers);
  - user pointers (HMM);
  - file descriptors for DRM objects.

### 8.7 Limits of P1

- **`nm -u` sees only calls that remain after inlining.** Inline functions and macros show
  up only in the header count.
- **Only `modinfo` dependencies were followed.** A module loaded later by name
  (`request_module`) would be missed.
- **One configuration:** KFD, SI, CIK, ACP and ISP were off.
- **The export site is the first `EXPORT_SYMBOL*` match for each name** in the tree. The
  search found none for 29 names. They are macro-generated: thunks, static calls,
  tracepoints, module parameter types and `kstrtouint_from_user`. They are counted as
  above.
- **Built only.** Nothing was loaded or run.

## Licences of the sources drawn on

- **Linux amdgpu:** the MIT permission notice (`amdgpu_drv.c` header).
- **libdrm:** MIT. `amdgpu.ids` is data from AMD, as shipped in libdrm.
- **Mesa `src/amd/common`:** MIT.
- **linux-firmware's amdgpu files:** "Redistributable. See LICENSE.amdgpu for details",
  `SPDX-License-Identifier: LicenseRef-LICENSE.amdgpu`
  (`linux-firmware-20261124/WHENCE:2267`, `:3012-3013`). `LICENSES/LICENSE.amdgpu` allows
  redistribution in binary form, unmodified, without reverse engineering (§2.3).
- **drm-kmod:** BSD-2-Clause, MIT and GPLv2 together, as its port says
  (`freebsd-ports/graphics/drm-latest-kmod/Makefile:11-12`). FreeBSD's LinuxKPI: read for
  facts only.
- **OpenBSD's drm:** read for facts only.
- **idumych's radeon_hd:** MIT (`radeon_gpu.h:1-4`); the GFX8 register headers keep Linux's
  licence (`gfx8/amd/README`).
