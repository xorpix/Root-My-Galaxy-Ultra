# Galaxy A17 5G experimental CVE-2026-98260 candidate

[Issue #108](https://github.com/xorpix/Root-My-Galaxy-Ultra/issues/108) requested
support for the following exact build. This candidate is **`tested=0`** until
validated on hardware.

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

## Candidate scope

- **KernelSU only** through diabl0w's bundled `df/ksud` daemon, the only bundled
  daemon carrying an `android13-5.15` driver. Manager package is
  `me.weishu.kernelsu`.
- Bridge is RMGU's own `dfroot.c` rebuilt for `android13-5.15` with
  `module_exit` and symbol-size return-stub guards, loaded by the escalated
  98260 child from a pre-plant memfd. `ko_patch` and OneSU modules are not used.
- **Exact identity only**: bound to model `SM-A176B`, device `a17x`, incremental
  `A176BXXS9DZL2`, SDK 37, `arm64-v8a`, 4 KB pages, `uname.release` and exact
  `uname.version`. November `A176BXXS8DZK5` reports the same `uname -r` but has
  slightly different symbol addresses and is refused.
- **Not included**: SusFS, root-before-unlock, DirtyFrag route, any other
  A17 variant or firmware. Root is ephemeral and clears on full reboot.

## Validation procedure

1. Fully reboot the phone before the first attempt.
2. Install official KernelSU manager (`me.weishu.kernelsu`) before running so
   manager pairing is present. Do not install extra KernelSU modules for this test.
3. Enable wireless debugging, pair Shizuku and start it so `id -u` is `2000`.
4. In RMGU select backend **KernelSU** and **Use Shizuku**. Run once.
5. If it fails, times out, hangs, prints PARKED, or freezes: **do not retry in
   the same boot**. Fully reboot (hold Power + Volume Down about 10 s if needed).
   A failed UAF can leave a stale timer node that panics if reaped or killed.
6. Report back the complete RMGU log (and `/data/local/tmp/rmgnext-cve98260-worker.log`,
   `/data/local/tmp/.ll.log` via `adb shell` or bugreport if root did not come up).
   If the phone reboots or freezes, also capture `/proc/last_kmsg`, pstore or an
   `adb bugreport` afterward.

Passing `ROOT DONE` is not proof by itself: confirmation requires `su -c id`
returning `uid=0` with `u:r:ksu:s0` and the manager reporting the driver live.
