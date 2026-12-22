# GPU temperatures in ActivityMonitor (plan phase 4)

amdgpu's sensors are published as read-only nodes in the form ActivityMonitor already reads.
This note is written before the code (AGENTS.md §9). Linux files are cited from
`linux-7.3`, RenkuOS files from `renkuos-source`. The driver files named are in the driver's
dev tree.

## 1. What ActivityMonitor reads

- It lists every folder `/dev/power/*_thermal` (`src/apps/activitymonitor/SystemInfoHandler.cpp:84-101`).
- Each node in such a folder is a sensor if a `pread` at 0 returns text with
  `Current Temperature: ` followed by a number (`:113-136`, `:163-178`).
- A sensor is named by `B_GET_DEVICE_NAME`, or by its path when that fails (`:138-156`).
- The list is built once, when ActivityMonitor first asks (`:76-78`), so the nodes must
  exist before it starts. They do: the driver loads when app_server opens `/dev/graphics`
  (M1 note 4.5).
- amd_thermal's read gives the form: `"  Current Temperature: %u.%u C\n"`
  (`src/add-ons/kernel/drivers/power/amd_thermal/amd_thermal.cpp:92-117`).

## 2. What is published

- A legacy driver can publish any path. devfs takes each string from `publish_devices`
  whole (`src/system/kernel/device_manager/legacy_drivers.cpp:302-336`). So the graphics
  driver also publishes `power/amdgpu_thermal/<n>`.
- There is one node per temperature that amdgpu shows on this card, in amdgpu's order:
  `temp1_input` edge, `temp2_input` junction, `temp3_input` mem
  (`drivers/gpu/drm/amd/pm/amdgpu_pm.c:3634-3648`; labels at `:79-87`).
- **Which ones amdgpu shows** is decided by amdgpu's own rule: the hwmon group's
  `is_visible`, `hwmon_attributes_visible` (`:3731`, group at `:3923-3931`). The node calls
  it as sysfs would, through the groups the layer's hwmon device keeps
  (`layer/src/linux/hwmon.c`, `hdev->groups`). For example, junction and mem are hidden on
  APUs and before GC 9.0 (`:3878-3886`).
- There is no hwmon device without DPM (`amdgpu_pm.c:4741-4742`), or if registering failed.
  Then no node is published.
- **Names:** `amdgpu <bus>:<device>.<function> <label>`, for example
  `amdgpu 03:00.0 junction`. The label is amdgpu's own.
- **Content:**
  - each node: `  Current Temperature: X.Y C`, from amdgpu's value in millidegrees
    (`:3568`);
  - the first node also gets `  Fan Speed: N RPM` and `  Average Power: X.Y W`, if amdgpu
    shows `fan1_input` and `power1_average` on the card (same `is_visible`; units at
    `:3591`, `:3615`; the power sensor is in milliwatts, `include/kgd_pp_interface.h:155`).
    ActivityMonitor reads only the temperature line.
  - A line whose value amdgpu couldn't read is left out. The text has no terminating NUL,
    as a file's wouldn't. ActivityMonitor terminates what it reads (`:170-173`).

## 3. How values are read

- With SYSFS off, `sysfs_emit` is Linux's stub and returns 0 (`include/linux/sysfs.h:750-753`).
  So amdgpu's hwmon `show` functions print nothing, and the node can't call them.
- Instead it calls what those functions call:
  - `amdgpu_pm_get_sensor_generic` for temperatures and power (`amdgpu_pm.c:1448-1464`, as
    `:2847-2884` and `:3352-3365` do);
  - for the fan, `amdgpu_dpm_get_fan_speed_rpm` between `amdgpu_pm_get_access_if_active`
    and `amdgpu_pm_put_access`, as `:3105-3125` does.

  That keeps amdgpu's checks:
  - no read during a reset, before full init, or in suspend (`:141-153`, `:182-200`);
  - `pm.mutex` around the firmware's read (`amdgpu_dpm.c:519-538`).
- These three functions are static in `amdgpu_pm.c`. **Patch 0004** removes `static` from
  them and changes nothing else. Their prototypes are in the node's own file.
- The card is reached as the console does it (M2 note 9): `renku_drm_device_call`, under the
  bind lock, so amdgpu can't be removed during a read.
- **Caching:** a reading is kept for 500 ms and served to every reader in that time. The
  number of firmware requests is then bounded, however many programs read (a design
  choice; see §4).

## 4. Threats (R9 §6.3)

| Threat | Answer |
|---|---|
| A program learns something it shouldn't | Temperatures, fan speed and average power are public on Linux too: hwmon files are 0444 (`S_IRUGO`, `amdgpu_pm.c:3634-3653`). Like `acpi_thermal`, the nodes are readable by every team. They give no addresses and no other program's data |
| A program changes the card's thermal or power behaviour | Nothing can be written: an open for writing is refused, the write hook fails, and the only control op is `B_GET_DEVICE_NAME`. No clock, power limit, fan or threshold is reachable (AGENTS.md §6) |
| A hostile buffer in read | The VFS checks the user range before the driver's read (`src/system/kernel/fs/fd.cpp:857-858`). The text is built in a kernel buffer and copied with `user_memcpy` |
| A hostile buffer in `B_GET_DEVICE_NAME` | Ioctl buffers reach the driver unchecked (`fd.cpp:539-548` checks only FIONBIO). The node checks the whole range with `IS_USER_ADDRESS`, as the display node checks its signature buffer, then uses `user_strlcpy` |
| A program floods reads to keep the firmware and `pm.mutex` busy, slowing amdgpu's own power management | The 500 ms cache: at most one round of firmware reads per half second for all readers together. Linux has no such bound |
| A read races amdgpu's removal | The read runs under the bind lock; unbound, it fails with `ENODEV` |
| A read during reset or suspend | amdgpu's own check returns `EBUSY` or `EPERM` (`amdgpu_pm.c:146-150`, `:195-197`). The node then gives no temperature line, so ActivityMonitor skips the reading. It doesn't crash |

## 5. Tests (lighter)

- On the VM: the build.
- On the machine (phase 5):
  - ActivityMonitor lists the sensors;
  - the values are compared with amdgpu's own readings under Linux on the same card
    (`/sys/class/drm/card*/device/hwmon/hwmon*/temp*_input`, no root; M1 note 11);
  - `cat` of each node;
  - `B_GET_DEVICE_NAME` with a kernel address and with length 0, both refused; a short
    buffer gets the name cut short.

## 6. Not verified

- Which sensors amdgpu shows on the RX 9060 XT: read from the rule, to be seen on the
  machine.
- Whether the SMU answers the fan and power reads on this card: seen only on the machine.
- The 500 ms period is a choice, not measured against the firmware's update rate.
