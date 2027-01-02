# Galaxy A17 5G experimental CVE-2026-98260 candidate

[Issue #108](https://github.com/xorpix/Root-My-Galaxy-Ultra/issues/108) requested
support for the following exact build. This candidate is **`tested=0`** and its
profile stays **`verified=0`** until a run is validated on hardware end to end.

| Field | Required value |
|---|---|
| Model / device | `SM-A176B` / `a17x` (Exynos 1330, `s5e8535`) |
| Firmware incremental | `A176BXXS9DZL2` |
| Kernel | `5.15.197-android13-3-34492332` |
| Kernel build string | `#1 SMP PREEMPT Mon Dec 14 09:45:12 KST 2026` |
| Android / API | Android 17 / SDK 37 |
| ABI / page size | `arm64-v8a` / 4096 bytes |

## Why CVE-2026-98260 and not DirtyFrag or 99491 offsets

- **DirtyFrag (CVE-2026-43284)** is fixed at the `2026-11-05` security patch
  level. `A176BXXS9DZL2` is on the December 2026 patch. Downgrading to November
  `A176BXXS8DZK5` is blocked by Samsung anti-rollback (bootloader bit 8 vs 9).
- **CVE-2026-99491** has no A17 profile upstream, and RMGU's 99491 port embeds
  only `android16-6.12` bridges and daemons that embed only
  `android16-6.12_kernelsu.ko`. Offsets alone cannot run on 5.15.
- **CVE-2026-98260** is not in the Nov/Dec 2026 Android bulletins and was fixed
  upstream in Linux `5.15.226` (device base is `5.15.197`). Disassembly of
  `DZL2` `begin_new_exec` confirms `posix_cpu_timers_exit`/`exit_itimers` still
  run **after** `unshare_files`/`set_mm_exe_file`/`exec_mmap`. In
  `jonrazta89/1Root-S26#72` the reporter's device also passed tracefs prechecks
  and learned timer/cred call sites from live trace.

## Candidate scope and the five backends

All five RMGU backend flavors are offered on this exact A17 build only. One
flavor can be active per boot, and one exploit attempt is allowed per boot
(`DfBootAttempt` boot claim plus native and Java same-boot parked markers).

| Flavor (id) | A17 driver / UAPI | Bundled daemon asset | Matching manager (UAPI 7) | Manager package / signer check |
|---|---|---|---|---|
| KernelSU (`kernelsu`) | `32778 / 7` | `asset://cve98260/ksud/kernelsu` | `32778` (`v3.3.2-11-g28e7f5ed`, build `51957293983`) | `me.weishu.kernelsu`, cert `c371061b…` (official tiann signer, matches driver `EXPECTED_HASH`) |
| KernelSU-Next (`kernelsu-next`) | `33769 / 7` | `asset://cve98260/ksud/kernelsu-next` | `33769` (`v3.4.2-414-g020e3080`, build `51958879144`) | `com.rifsxd.ksunext`, cert `79e59011…` (matches driver hash) |
| BakaSU (`resukisu`) | `35353 / 7` | `asset://cve98260/ksud/resukisu` | `35353` (`v1.0.0`, build `51916724429`, `-arm64-v8a-release.apk`) | APK package `com.resukisu.resukisu`, cert `d3469712…` (in driver signer table; multi-manager enabled) |
| KowSU (`kowsu`) | `32805 / 7` | `asset://cve98260/ksud/kowsu` | `32803` (`v3.3.2-36-gdf4de3f2`, UAPI 7, build `50653182071`) | `com.kowx712.supermanager`, cert `484fcba6…` (matches driver hash) |
| SukiSU Nova (`sukisu`) | `35204 / 7` | `asset://cve98260/ksud/sukisu` | `35219` (`v3.0.1`, UAPI 7, Forgejo `manager-ci` arm64 APK) | `com.sukisu.nova`, cert `947ae944…` (matches driver `947ae944…` signer/fallback) |

Exact manager download URLs are pinned in `Cve98260Catalog.backends` (also listed
in the issue reply). Four come from `nightly.link` as ZIP archives: download the
ZIP, extract the listed APK (for BakaSU choose `-arm64-v8a-release.apk`), and
install it. SukiSU Nova's is a direct arm64 APK on its official Forgejo host
(`git.nya.shirkneko.top:20003`); the older Codeberg `zako_nya/SukiSU` mirror URL
currently answers HTTP 404. GitHub Actions artifacts expire (these expire in
March 2027); each flavor's `officialBuildUrl` is recorded alongside its download
URL, and RMGU's **KernelSuManager** opens the pinned direct URL on this exact A17
build unless the user typed a different custom version override.

Do **not** substitute an older official release tag such as KernelSU v3.3.0
(UAPI 2) or v3.3.1 against these UAPI 7 drivers: the manager rejects or hides
functions on a UAPI mismatch. Matching UAPI alone is necessary but not
sufficient; signer and flavor must match too. If Android refuses to install a
manager over an existing app with a different signer, uninstall the old manager
app first (uninstalling the manager app does not unload a kernel driver, but on
A17 you must still fully reboot before another exploit attempt).

### How A17 drivers and daemons are built

- Source revisions are the exact `tools/backend-refresh/targets.json` pins, and
  compatibility patches are the exact `backends/<flavor>/build-manifest.json`
  `rebased_patch` files (`samsung-compat-<ver>.patch`) with pinned SHA-256. Our CI
  builder (`tools/build_a17_backends.py`, run on `ubuntu-24.04` by
  `.github/workflows/a17-backend-bundle.yml`) verifies commit, commit count,
  version formula, UAPI header layout, and `patched_source_sha256` file hashes
  from `build-manifest.json` after patching and `cargo fmt`.
- Kernel drivers are built against `ghcr.io/ylarod/ddk-min:android13-5.15-20260828`
  (manifest SHA-256 `9e68cd9fcab748584755d31ba88ef134efc938dbde17f258c2652315f6cd81cd`,
  clang `clang-r450784e`, `UTS_RELEASE` `5.15.202-android13-5.15.202_r00-dirty`)
  with `CONFIG_KSU=m`, `CONFIG_KSU_SAMSUNG_KDP=y`, `CONFIG_KSU_SAMSUNG_RKP=y`,
  `CONFIG_KSU_SAMSUNG_DEFEX=y`, `CONFIG_DEBUG_INFO_BTF_MODULES=` (and BakaSU's
  `CONFIG_KSU_TRACEPOINT_HOOK=y` and `CONFIG_KSU_MULTI_MANAGER_SUPPORT=y`).
  `CONFIG_KSU_SAMSUNG_NO_PATCH_TEXT` is not set; compat-patch `patch_text`
  bypass stays runtime-scoped to `s5e9965`.
- Each `ksud` embeds only its own `android13-5.15_kernelsu.ko` from
  `userspace/ksud/bin/aarch64/`, and the builder verifies the exact built `.ko`
  decompresses out of the daemon (`extract_driver`). A17 assets live under
  `app/src/main/assets/cve98260/ksud/<flavor>`; shared `azhl/<flavor>/ksud` (6.12)
  and `df/ksud` (diabl0w UAPI 4, used by DirtyFrag/Fold7) are **not modified**
  and are no longer used by A17. Per-flavor hashes, driver hashes and upstream
  commits are recorded in `app/src/main/assets/cve98260/backends-manifest.json`.
- Patched `late_load` runs in the foreground without daemonizing, stages
  `/data/local/tmp/.ksud-stage` to `/data/adb/ksud`, loads `android13-5.15` via
  `ksuinit`, runs `finish_install` (busybox/bootctl/waitsys, restorecon, Samsung
  composer soft-reboot hooks) and stage scripts, and does not restart the
  manager app. BakaSU/Next `ksuinit` also refuse module initialization if any
  kernel symbol stays unresolved (logged in `/data/local/tmp/.ll.log`).

### Bridge and native behavior

- All five RMGU `dfroot.c` bridges are rebuilt for `android13-5.15` and embedded
  in `exploit` (`bridge_images.S`); `profile.c` allowlists the five exact
  `RMGU_FLAVOR` ids and `ksu_prepare_module` selects the matching bridge (failing
  closed otherwise). `ko_patch`, OneSU modules and `allow_shell` are not used.
- Bridge `.ko` runs the staged per-flavor `ksud late-load` in `u:r:init:s0`,
  touches `/dev/dfm0` once a backend module is live or `/dev/dfm1` on failure,
  and returns `-ENODEV` by design after starting its UMH command (normalized to
  `ksu_ret = 0` and exit `0` by `bridge_child.c` since `test5`).
- **UI completion on parked holders (`test6`)**: when earlier failed plants
  (or non-SIGKILL clean exec exits conservatively held by `si.si_code !=
  CLD_KILLED`) left held zombies (`g_held > 0`), native still prints `ROOT DONE` /
  `KSU_CHAIN_OK` and then `park_forever`s to keep zombies from being reaped by
  init. `Cve98260Launch` now returns `0` immediately on `KSU_CHAIN_OK` without
  killing or waiting on the holder, and `DfRunner` verifies via `/dev/dfm0` or
  `NativeProbe.isKernelSuActive()`. Held zombies are never killed or reaped;
  `park_forever` writes the `CVE_PARKED_FILE` boot marker so neither Java nor
  native preflight allows another attempt in the same boot.
- **Exact identity only**: bound to model `SM-A176B`, device `a17x`, incremental
  `A176BXXS9DZL2`, SDK 37, `arm64-v8a`, 4 KB pages, `uname.release` and exact
  `uname.version`. November `A176BXXS8DZK5` reports the same `uname -r` but has
  slightly different symbol addresses and is refused.
- **Not included**: SusFS, root-before-unlock/early root, DirtyFrag page-cache
  route on A17, any other A17 variant or firmware. Root is ephemeral and clears
  on full reboot. `ko_patch`/OneSU modules are not included.

## Trigger summary (`test4`, retained in `test5`/`test6`)

`test4` replaced the 6.12 `mprotect` `mmap_lock` lockers (unable to interrupt
DZL2's uninterruptible `down_read(&old_mm->mmap_lock)` in `exec_mmap`) with 32
`pread` reader threads on independent `/proc/<pid>/personality` and
`/proc/<pid>/syscall` fds contending on `exec_update_lock`, plus `killer_fn`
waiting for `ESRCH` on the old thread id (`de_thread`) and sending `SIGKILL`.
Warmup gates on positive-byte reads before timers are created. See
`app/src/main/cpp/cve98260/ORIGIN.md` for the full disassembly reasoning.

## Validation procedure (per flavor)

1. Perform a **full clean reboot** before testing any flavor, and before switching
   to another backend or retrying after any failure.
2. Install the **matching UAPI 7 manager** for the backend you plan to select
   from the table above (for KernelSU this is `32778` CI, not v3.3.0/v3.3.1).
   Keep only one kernel's manager active at a time to avoid confusion.
3. Enable wireless debugging, pair Shizuku (or Shizuku-Next, shell UID 2000) and
   start it so `id -u` returns `2000`.
4. In RMGU under **Settings → Root Management → KernelSU flavour**, choose the
   backend you want to test (`Use Shizuku` on). Check **Manager version** row
   offers that flavor's pinned version, and tap the manager row to install/open it.
5. Run once. Do not enable module wipe or extra modules for the first test.
6. Expected RMGU result: exploit step completes and verify step reports the
   backend active (`dfm0` or native probe). Then open that flavor's manager:
   confirm it reports the driver working (version / UAPI 7, not "Kernel update
   required" or "uapi mismatch") and shows the Superuser/Modules tabs.
7. In a terminal with root grant approved in that manager (or `adb shell` after
   granting shell/RMGU su in the manager), verify:
   `su -c id` prints `uid=0` and SELinux context `u:r:ksu:s0` (or the backend's
   root domain as reported; record the exact context printed).
8. If it fails, times out, hangs, prints PARKED, or freezes: **do not retry in
   the same boot**. Fully reboot (hold Power + Volume Down about 10 s if needed).
   A failed UAF can leave a stale timer node that panics if reaped or killed.
9. Report back the complete RMGU log, the selected backend and manager version,
   plus `/data/local/tmp/rmgnext-cve98260-worker.log` and `/data/local/tmp/.ll.log`
   (`adb shell cat ...`, or pull after reboot if root did not come up). If the
   phone reboots or freezes, capture `/proc/last_kmsg`, pstore or `adb bugreport`.

Passing `ROOT DONE` alone is not `verified=1`: confirmation requires `su -c id`
returning `uid=0` with `u:r:ksu:s0` (or documented backend root context) and the
matching manager reporting the driver live. Hardware results for `test5` and
earlier on KernelSU are recorded in issue #108; `tested=0` remains until those
criteria are met on the candidate being shipped.
