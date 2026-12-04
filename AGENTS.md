# Working on the RenkuOS GPU drivers

Rules for anyone working here, person or coding agent. They bind every change.
[README.md](README.md) says what the project is. `docs/PLAN.md` says what is being done now;
it is kept on the working machine and is not tracked.

A plausible guess about a GPU or a kernel does not fail loudly. It gives a driver that loads
and then corrupts memory, or a design built on an interface that does not exist. If a rule
and a deadline conflict, the rule wins.

## 1. Research, never guess

- **Read every fact from a source,** never from memory or from how another system probably
  does it. This covers every register, ioctl, structure field, firmware file, API and package
  name.
- **Cite it** as `path:line` in a named reference clone (§2), so anyone can check it at the
  same commit.
- **Mark it if it can't be verified:** say so in the note or the commit message, as well as in
  conversation. A flagged unknown is acceptable; a silent guess is not.
- **Hardware facts are confirmed on the hardware.** A PCI ID, a chip name or a firmware
  version is read off the machine (`listdev`, the syslog) as well as from the source.

## 2. Reference sources

- **Every source you read or cite is a local clone in the reference directory.** That is
  `REFS_DIR` in `tools/local.conf`, by convention `~/third_party`. Read the clone, not a web
  page or memory.
- **Each clone is pinned in [docs/SOURCES.md](docs/SOURCES.md)** to a release tag, or to a
  commit. Use a commit only when that is better, for example a project with no releases, or
  a pull request under review. Record why, and the date the pin was checked.
- **Check for a newer release before starting on a project:** `tools/fetch-refs.sh --check`
  (`git ls-remote --tags`). Plan from the newest release.
- **A newer version gets a new clone** (`<project>-<version>`). The old one isn't moved, so
  notes that cite it stay true. Sources pinned to a branch commit are the exception: their
  clone may move to a newer commit, and the pin is updated.
- **A missing source is added to SOURCES.md and fetched** (`tools/fetch-refs.sh`), never
  guessed at.
- **A reference clone is never edited.** Development happens in separate dev trees.

## 3. A fresh design

- **No earlier port's code is used.** The design is made here, from the sources above.
- **Reused code keeps its credit.** Where code is reused from another project (Linux, FreeBSD,
  OpenBSD, NVIDIA's open kernel modules, Mesa, another RenkuOS driver), it keeps its licence
  header and authors. The commit says where it came from, at which version.
- **Licences don't decide the design.** Use whatever works best. Record each source's licence
  in its research note, and follow RenkuOS's contribution rules when preparing a pull
  request.

## 4. Nothing from your machine in a tracked file

- **Tracked files are public.** Leave out home-directory paths, host names, user names, email
  addresses, passwords, keys, serial numbers and descriptions of anyone's machines.
  RenkuOS's own layout is not private: `/boot/home/config/` and `/boot/home/.ssh/` are the
  same on every install, and may be named.
- **Machine settings go in `tools/local.conf`,** which is not tracked. Documents refer to the
  setting (`REFS_DIR`, `RENKU_TEST_HOST`) or to a public URL.
- **Hardware is named by its product and PCI ID** ("an RTX 4060, 10de:2882"), never by whose
  machine it is in.
- **`tools/check.sh` looks for leaks** and the pre-commit hook runs it. Put your own words to
  catch (machine names, your email) in `tools/private-words`, which is not tracked.

## 5. Honest reporting

- Never report a build, a test or a milestone as passing without having run it. "It should
  work" is not "it works".
- Each result says what was run, on what hardware and RenkuOS build, how many times, and what
  was seen.
- If a step was skipped, say so.
- Hardware behaviour, such as a picture on a screen or a machine that stays up, is seen by a
  person. Report who saw it.

## 6. Test machines

- **A driver under test is installed as a non-packaged add-on,** never into the system
  package. Then booting with "Disable user add-ons" (in the boot menu's safe mode options)
  brings the machine back.
- **On a machine with one GPU, a broken driver can leave a black screen.** So ssh is the
  console, and the syslog (`/boot/system/var/log/syslog`, the `B_SYSTEM_LOG_DIRECTORY`) is
  read over ssh after every boot.
- **Note the pkgman rollback state before installing anything,** so the machine can be put
  back.
- **Touch only the disk RenkuOS runs from.** Test machines may have other operating systems
  on other disks; never write to, mount read-write, partition or format any of them.
- **Every RenkuOS machine used here needs the graphics packages in
  [docs/SETUP.md](docs/SETUP.md).** Check with `tools/graphics-pkgs.sh check <host>` before
  relying on one.
- **A person is usually at the test machine, and sees its screen.** So:
  - **say before you reboot it,** or run anything that may hang it, and wait for a yes;
  - **never take down or disconnect the network interface you reach it over.** A reconnect
    can open a password window and wait for someone;
  - **check which OS is running** (`uname -a`) before a command, when the machine also boots
    another OS (SETUP.md, *A machine with another operating system*).
- **Don't wear out or overheat the hardware.** Test machines can't be replaced. So:
  - a load test runs only as long, and as hard, as its purpose needs, in short phases with
    pauses between;
  - temperatures are read during the test where the system can read them. Where it can't,
    say so, and keep the load short;
  - GPU tests never raise clocks, voltages, power limits or fan curves, and never take
    over the card's own thermal protection;
  - when asking to run a test, say how hard and for how long it loads the machine.
- **Root on another OS is the person's.** Commands that need `sudo` there are given to them to
  run, not typed by an agent.

## 7. Contributing to RenkuOS

- **Kernel code goes to RenkuOS/Source as pull requests,** following its own `AGENTS.md` and
  `contributors.md`. Read them in the reference clone (§2) before preparing one: they set the
  commit format, the size limits and how a series is split.
- **Userland packages go to RenkuOSPorts as recipes,** following its rules.
- **Each pull request says how it was tested,** on which hardware, and what was not tested.
- **Agents never push** or open pull requests. They prepare the branch and the text, and a
  person pushes.

## 8. Before you stop

- Check the change against §9, security.
- Run `tools/check.sh`.
- Commit finished work, with a message that says what and why.
- Write down anything learned that the next person needs in the matching research note or
  `docs/PLAN.md`, not only in conversation.

## 9. Security

GPU drivers run in the kernel, and every program can reach them. A shortcut here is a hole in
RenkuOS, and no deadline justifies one. If you're not sure whether something is safe, research
it (§1) or ask. Don't guess.

- **Security is part of the design from the start.** Before the kernel code for a feature is
  written, its note says what a hostile program could do with it and how the design stops
  that. The project's security model is a research note of its own,
  [R9](docs/research/R9-security-model.md). Follow it, and change
  it only with the person's agreement.
- **Every value from a program is untrusted.** That covers:
  - ioctl arguments, sizes, offsets and counts;
  - handles, and pointers inside structures.

  Follow RenkuOS's rule for user data (`renkuos-source/docs/develop/kernel/system_calls.rst:160-170`):
  - check each pointer with `IS_USER_ADDRESS`;
  - copy the data into kernel memory with `user_memcpy`;
  - enforce maximum sizes;
  - fail with `B_BAD_ADDRESS`.

  Check the arithmetic on sizes and offsets for overflow.
- **A program reaches only what it created, or what it was explicitly given.**
  - Handles belong to an open device, never to a global name that another team could guess.
  - Sharing goes through an explicit pass of a descriptor.
  - A team's objects and mappings are freed when it closes the device or dies.
- **Never weaken an existing protection to make something work.** That includes:
  - an area's protection or cloneability;
  - device permissions;
  - a check in RenkuOS or in imported code.

  If a design needs one weakened, stop and ask.
- **Imported code keeps its checks.** A compatibility shim must never turn a failing check in
  Linux or BSD code into a success, or skip it.
- **Firmware comes only from a pinned source** (linux-firmware, or NVIDIA's release). Its source
  and checksum are recorded.
- **Test the failure paths, not only the good one.** Each ioctl is tested with bad sizes, bad
  handles, bad pointers and another team's handles. Record what was not tested.
- **Report a security problem privately to the person,** not in a public issue or pull
  request, until they decide how to disclose it. RenkuOS has no `SECURITY.md` yet
  (`renkuos-planandgovernance/README.md:75`).
