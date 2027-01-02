# CVE-2026-98260 provenance and RMGU adaptations (experimental A17 candidate)

This directory is an **unverified (`tested=0`) experimental candidate** for
Galaxy A17 5G `SM-A176B` / `a17x` on build `A176BXXS9DZL2` (issue #108). It is
not a general 5.15 port, not DirtyFrag, and not enabled on any other model,
incremental, SDK, ABI, page size or kernel build.

## Upstream inputs

- **1Root-S26**, <https://github.com/jonrazta89/1Root-S26>, commit
  `48e8339fd00a1d495394460e17792092e0a82035` (MIT; `LICENSE-1ROOT`):
  - `app/native/cve98260.c` -> `cve98260.c` (POSIX CPU timer UAF; originating
    PoC `woshigenm/CVE-2026-98260`, also MIT).
  - `src/vuln_precheck.h` -> `vuln_precheck.h`.
  - `src/trace_ids.h` -> `trace_ids.h` (only the `kernel_profile.h` include was
    changed to `profile.h`).
  - `src/lifecycle.h` -> `lifecycle.h`.
  - `app/native/ksu_child.h` -> `ksu_child.h` (wire layout unchanged).
- **Bridge kernel modules (five flavors)**: all five
  `bridge/dirtyfrag-android13-5.15-<flavor>.ko` files
  (`kernelsu`, `kernelsu-next`, `resukisu`, `kowsu`, `sukisu`) are rebuilt from
  RMGU's vendored `app/src/main/cpp/dirtyfrag/lkm/dfroot.c` (GPL-2.0, upstream
  diabl0w/DFRoot `7a6513a` plus RMGU's `module_exit`, SELinux fallback, direct
  DEFEX patch and symbol-size return-stub guards) with `build_df_lkm.py`'s
  renderer against `ghcr.io/ylarod/ddk-min:android13-5.15-20260828`
  (manifest sha256 `9e68cd9fcab748584755d31ba88ef134efc938dbde17f258c2652315f6cd81cd`,
  `clang-r450784e`), built in CI by `tools/build_a17_backends.py --bridges`.
  Package command is `me.weishu.kernelsu` for `kernelsu`, `com.rifsxd.ksunext`
  for `kernelsu-next`, `org.bakasu.bakasu` for `resukisu`, and blanked override
  (daemon default `com.kowx712.supermanager` / `com.sukisu.nova`) for `kowsu` and
  `sukisu` via `derive_kowsu`. All sizes, command hashes and SHA-256 values are
  recorded in `bridge/provenance.json`. The bridge contract is RMGU's standard
  staged `{STAGED}/ksud` `late-load` command; it now runs RMGU's patched
  per-flavor android13-5.15 `ksud` rather than `df/ksud` (details in
  `docs/A17-5G-CANDIDATE.md` and `assets/cve98260/backends-manifest.json`).

## Profile derivation (exact `A176BXXS9DZL2` only)

`app/src/main/assets/cve98260/profiles/A176BXXS9DZL2.profile` was derived
offline from the official Samsung FUS `SM-A176B` (`TUR`) package
`SM-A176B_4_20261214150140_9nq9hjaqkl_fac.zip.enc4` (version
`A176BXXS9DZL2/A176BOXM9DZL2/A176BXXS9DZL2/A176BXXS9DZL2`, binary CRC32
`4209678218`). Its `boot.img` kernel banner and `init_uts_ns` are:

- `release`: `5.15.197-android13-3-34492332`
- `version`: `#1 SMP PREEMPT Mon Dec 14 09:45:12 KST 2026`

All nine symbols independently posted by the issue reporter from their own
`DZL2` `boot.img` match our extracted kallsyms byte-for-byte. BTF layout and
capstone disassembly from that `boot.img` establish:

- Vulnerability present: in `begin_new_exec`, `unshare_files` (`+0x4a4` call
  offset from function base), `set_mm_exe_file` and `exec_mmap` all run **before**
  `posix_cpu_timers_exit`/`exit_itimers`, so the upstream fix (`posixtimer_exec`
  immediately after `de_thread`) is absent.
- `timer_site` = `0xffffffc0081ba768` (return address of `kmem_cache_alloc`
  inside `do_timer_create`; `timer_alloc` = `0x108`, BTF `sizeof(k_itimer)`).
  Cross-check with reporter's live trace `timer_site` `0xffffffc008392768`:
  page offset `0x768` matches and `live - static = 0x1d0000` is page-aligned
  (1Root's S916B fallback profile produced non-page-aligned `0x18bab4`).
- `cred` BTF size `176` (`0xb0`), `uid` offset `4`, `euid` offset `0x14`,
  `cap_effective` offset `0x38`; `cred_alloc` = `0xc0` matches the reporter's
  live trace (`req=176`, `alloc=192`, 8/8 `setuid` allocations).
  `task_struct.cred` offset `0x798`, `k_itimer.it` (`timerqueue_node` rb_node)
  offset `0x78` match the payload's layout assumptions.
- `selinux_state` = `0xffffffc00a5d8fa0` with `enforcing` at BTF offset `0`
  (`checkreqprot` at 1, `initialized` at 2), so the `-7` zero plant clears
  `enforcing` without touching `checkreqprot`/`initialized`.
- KDP present (`cred_jar_ro` symbol present): `kdp_ro_cred = 1` selects the
  pre-commit `bprm->cred` evict path and refuses anything else.
- DEFEX `defex_creds_fast_hash` = `0xffffffc00a65d568` (`creds_fast_hash`
  symbol start; `creds_fast_hash[32769]` spans `0x40008` bytes ending at
  `mem_cache`).

## Exact RMGU adaptations

- **Single static executable**: `main.c` dispatches `"wait"` directly to
  `bridge_child.c`'s `rmgu_bridge_wait()` with no `.so` or `dlopen`.
- **No `ko_patch` and no symbol table**: `ksu_prepare_module()` stages the
  embedded `android13-5.15` KernelSU bridge into the pre-plant memfd; the child
  loads it from that memfd (`finit_module` flags 0, then flags 3 ignoring
  vermagic/CRC, then in-memory `init_module`), treating `0` and `ENODEV` as
  bridge success. No stock KSU module control probe is ever loaded.
- **Runtime profile only**: `profile.c` loads all fields from the staged
  `CVE98260_PROFILE` file (every key required exactly once; no compiled
  fallback offsets). Native preflight refuses unless `uname.release` and
  `uname.version` both match by exact `strcmp`, `uid/euid == 2000`,
  `CVE_KSU_MODE=1`, `RMGU_FLAVOR` is one of the five exact ids (`kernelsu`,
  `kernelsu-next`, `resukisu`, `kowsu`, `sukisu`), `kdp_ro_cred == 1`, canonical
  kernel addresses, and no same-boot `CVE_PARKED_FILE` marker exists.
  `ksu_prepare_module()` selects the embedded bridge matching `RMGU_FLAVOR`
  (fail closed on any other value). `--force` / `CVE98260_FORCE` is disabled
  and `CVE98260_RELEASE` override is removed.
- **BTF trace field offsets plus live self-check**: field offsets and sizes
  (`call_site` 8/8, `ptr` 16/8, `bytes_req` 24/8, `bytes_alloc` 32/8, free `pfn`
  8/8 and `order` 16/4, and `mm_page_alloc` `pfn` 8/8, `order` 16/4, `gfp_flags`
  20/4, `migratetype` 24/4) come from the `DZL2` `boot.img` BTF struct
  `trace_event_raw_mm_page_alloc` (size 32). Opening tracefs `format` (or `id`)
  files via `fopen` is blocked for shell on this One UI 9 build (proven by
  `test2` refusal and `[trace-ids] ... (probe)`), so nothing opens `format`.
  Before any UAF setup a non-destructive `verify_page_alloc_fields` self-check
  faults 256 anonymous pages and checks real trace_pipe_raw records for our PID
  have order 0, `__GFP_MOVABLE` (`0x08`) in `gfp` and `migratetype < 16`;
  failure refuses before any UAF work. Upstream's hardcoded 6.12 `mm_page_alloc` offsets read `gfp_flags`
  from `p+24` and `migratetype` from `p+32`; on 5.15 `gfp_flags` is a 4-byte
  `gfp_t` at `p+20` and `migratetype` at `p+24`, so 6.12 offsets read
  `migratetype` (0) as `gfp`, broke `is_spray_data_page()` and caused every
  burst to miss (`gfp=0` in reporter's test1 log). Entry Java support check
  `initialSupportRefusal` also accepts exact `Cve98260Catalog.matches`.
- **Page-aligned slide fail-closed checks**: both `calibrate_base` and
  `run_plant` refuse to use a non-page-aligned computed slide.
- **DZL2 trigger (`test4`)**: `test3` proved BTF trace offsets, live self-check,
  KASLR slide, `evict` cred leak, slab free and skb/anon page reclaim on hardware
  (5/6 plants reclaimed and reaped cleanly), but `enforce` stayed 1 because
  DZL2's `exec_mmap` uses uninterruptible `down_read(&old_mm->mmap_lock)` at
  `exec_mmap+0x60` after `down_write_killable(&sig->exec_update_lock)` at
  `exec_mmap+0x50`. The 6.12 mprotect `mmap_lock` locker trigger therefore
  could not interrupt `exec_mmap` with `-EINTR`: `exec_mmap` eventually
  returned 0 once `killer_fn` stopped its lockers, so `begin_new_exec` ran
  `posix_cpu_timers_exit` and `exit_itimers` before `SIGKILL` killed the zombie,
  leaving an empty timerqueue at reap. `test4` replaces the VMA `mprotect`
  lockers with concurrent `pread` readers on independent fds of
  `/proc/<pid>/personality` and `/proc/<pid>/syscall` (both call
  `down_read_killable` on `signal + 0x400` `exec_update_lock` inside
  `proc_pid_personality` / `proc_pid_syscall`), plus a warmup fail-closed gate
  requiring confirmed positive-byte reads before timers are created. After
  `de_thread` unlinks the old `etid` (`tgkill` `ESRCH` in `killer_fn`),
  `killer_fn` sends `SIGKILL` to `tgid` (the exec thread after `exchange_tids`),
  making `exec_mmap`'s killable `exec_update_lock` acquire fail with `-EINTR`.
  `begin_new_exec` then skips `posix_cpu_timers_exit`/`exit_itimers`, and
  `point_of_no_return` plus pending `SIGKILL` drives `do_exit` via `get_signal`
  (`CLD_KILLED`, status `0x9`) with the timer node still linked until reap.
  Non-SIGKILL zombie statuses still hold without reaping and burst misses still
  hold the zombie without reaping.
- **Bridge `ENODEV` report normalization (`test5`)**: `test4` on hardware
  verified `selinux permissive` (attempt 1), cap, uid/gid, euid and DEFEX plants
  and reached the exec'd bridge child as `uid=0 euid=0`. `dfroot_init` ran and
  returned its intentional `-ENODEV` (`errno=19`) after launching the `ksud`
  UMH command, but `bridge_child.c` copied raw `rc` (`-1`) into `rep.ksu_ret`
  and exited with status 2 (`0x200`), so `cve98260.c` failed with
  `loader failed stage=3 ret=-1 errno=0` and parked before its `/dev/dfm0` and
  `/sys/module/kernelsu` polling loop. `bridge_child.c` now sets `rep.ksu_ret = 0`
  on bridge success (`rc == 0 || errno == ENODEV`), preserves raw errno in
  `rep.ksu_errno` and exits `0` on `ok`, matching `try_finit`'s contract.
- **Post-load contract**: after child module-load confirmation, parent polls
  `/dev/dfm0`, `/dev/dfm1` and live backend sysfs entries and hands final
  verification to `DfRunner`. OneSU `ksugrant`/`shell` modes are refused in
  both `main.c` and `cve98260_worker_main`; linker `--gc-sections` removes
  unreferenced OneSU helpers, and ELF checks assert `ko_patch`, `ko-syms`,
  `allow_shell`, `root_stage` and `CVE98260_RELEASE` strings are absent.
- **Park safety**: `park_forever` writes `CVE_PARKED_FILE` with the current
  boot ID. Staged files live directly in `/data/local/tmp` under the fork's
  `rmgnext-` prefix and are registered in `StagedResidue.catalog`. The staged
  binary is `rmgnext-cve98260`, whose post-exec 15-character `comm` is
  `"rmgnext-cve9826"`; `lifecycle.h` tracks that string alongside
  `"yexec"`/`"yhelp"`/`"evcred"`. Java `Cve98260Launch` never calls
  `destroy()`/`destroyForcibly()` on uncertainty so held zombies cannot be
  handed to init by killing their holder.

- **Five backend flavors (`test6`)**: `DfCatalog.forDevice` returns five exact
  A17 profiles (`Cve98260Catalog.targetProfiles()`), one per `KernelSuFlavor`,
  each staging `asset://cve98260/ksud/<flavor>` (RMGU's own android13-5.15 driver
  embedded in RMGU's pinned patched `ksud`, driver/daemon hash-verified at CI
  build time). `Cve98260Launch` passes `RMGU_FLAVOR=<flavor.id>`, rejects
  unlisted flavor strings in `environment`, and passes exact profile checks.
  Manager offers/downloads on this exact A17 build default to the pinned UAPI 7
  manager build whose signer matches that driver (`Cve98260Catalog.backends`
  and `KernelSuManager`). Neither `azhl/<flavor>/ksud` nor `df/ksud` is modified.
- **`KSU_CHAIN_OK` with a parked holder (`test6`)**: `test5` on hardware reached
  `ROOT DONE` and `KSU_CHAIN_OK` and loaded diabl0w's driver (KernelSU Manager
  showed Working [Jailbreak mode]), with failed-plant / non-SIGKILL-held zombies
  kept alive in `park_forever`. Because `Cve98260Launch` previously waited for
  process exit (or stream EOF) while the holder stayed asleep in `pause()`,
  RMGU's exploit step spun until the silence deadline. `Cve98260Launch` now
  breaks out and returns `0` as soon as `KSU_CHAIN_OK` is read, leaving the
  holder process alive and never calling `destroy()`/`destroyForcibly()`, and
  `DfRunner` verifies through `/dev/dfm0` or `NativeProbe.isKernelSuActive()`.
  Native `park_forever` still writes `CVE_PARKED_FILE` with the current boot ID.

- **Kernel cleanup module `a17tclean.ko` (`test7`)**: `test6` hardware logs
  (pulled `rmgnext-cve98260-worker.log` plus SysDump `*#9900#` `last_kmsg`/
  `dumpstate_lastkmsg` and `eRR.p`) established two facts:
  1. The chain itself succeeded on A17: `ROOT DONE`, `KSU_CHAIN_OK`, UAPI 7
     KernelSU driver `32778` live, worker parked holding zombies.
  2. Kernel panics (`PC rb_erase`/`rb_next`, `LR timerqueue_del`, faulting on
     reallocated `k_itimer` `rb_node` fields) happened **during user-requested
     shutdown** (`sys.powerctl='reboot,userrequested'`) when Android `init`
     killed untracked process groups `mroot-keeper` (`15111`) and `magicroot`
     (`15114`) via SIGKILL after 3 s SIGTERM grace and reaped their dirty zombies
     (`do_wait` -> `wait_task_zombie` -> `release_task` -> `__exit_signal` ->
     `posix_cpu_timers_exit` -> `timerqueue_del` -> `rb_erase`).
  To make normal reboots clean, `tclean/a17tclean.c` (compiled in CI with
  `tools/build_a17_backends.py --bridges` and embedded via `bridge_images.S` as
  `tclean_start`/`tclean_end`) is loaded by `bridge_child.c` after bridge load
  from a second pre-fork memfd (`CVE_TCLEAN_MEMFD`). Using DZL2 BTF/disassembly
  byte offsets it walks `tasks` and `thread_group` lists under
  `write_lock(&tasklist_lock)` and resets `posix_cputimers` `bases[].tqhead`
  (`rb_root`, `rb_leftmost`, `nextevt = U64_MAX`, `timers_active = 0`,
  `expiry_active = 0`) **only** on `exit_state != 0` tasks (and on group signal
  bases when the group has no live threads). It returns `-EIO` (refuses module
  load) unless a second pass verifies zero remaining dirty bases. Burst-hit
  plants keep `test6`'s `waitpid` reaping: `test7` held burst-hit zombies before
  `waitpid`, which prevented `rb_erase` on the forged node and therefore skipped
  the write itself (`burst hit=1` then `selinux verify miss enforce=1` on hardware).
  Reaping burst-hit zombies is the write primitive; only held (`g_held`) zombies
  are left for post-bridge `a17tclean` cleanup and reaping.
  Parent `a17_reap_cleaned_zombies()` reaps only when sysfs `remaining_dirty`
  reads `0` and confirms via non-reaping `waitid(..., WNOWAIT)` and a final
  `remaining_dirty` check that nothing dirty remains; on success `g_held = 0`
  and worker/keeper exit normally. Any failure falls back to unchanged
  `park_forever` (`CVE_PARKED_FILE` marker written, zombies never reaped).

## Scope limits (explicit)

- Five RMGU backend flavors on this exact A17 build only; one flavor per boot
  and one exploit attempt per boot (reboot before switching or retrying). Each
  driver embeds the matching manager's UAPI 7 expectation and signer hash; using
  an older release manager tag with a different UAPI is refused by the driver or
  manager.
- Kernel driver `late-load` execution of these five android13-5.15 builds on
  Exynos 1330 (`s5e8535`, `android13-3` KMI generation) still requires hardware
  confirmation per flavor (`ksuinit` symbol resolution on 5.15, KDP/RKP/DEFEX
  paths, manager recognition and `su -c id` grant flow).
- No SusFS, no root-before-unlock, no DirtyFrag page-cache path. Shizuku
  wireless debugging (shell UID 2000) is required. Root is ephemeral.
- `verified=0` / `tested=0` until full device criteria (`su -c id` `uid=0` with
  `u:r:ksu:s0` and matching live manager) are confirmed on hardware.
