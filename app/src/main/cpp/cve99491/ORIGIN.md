# CVE-2026-99491 provenance

This directory adds a second exploit launch method for exact S26 Ultra kernel
profiles. It does not replace DirtyFrag, M3Q/GhostLock, a backend daemon or any
recovery path.

## Upstream inputs

- **1Root-S26**, <https://github.com/jonrazta89/1Root-S26>, commit
  `a569e377eaa0f7a361e12bfc75b4311d35ae624f` (`v1.2`). The imported files are
  `exp.c`, `hold.c`, `s26u_constants.h`, `s26u_profile.h`, `s26u_runtime.h`,
  and the four `S948*.profile` runtime profiles. Its MIT notice is retained in
  `LICENSE-1ROOT`.
- **gsmchen/CVE-2026-99491-SAMSUNG-S25-POC**, commit
  `f1e9f39f3bdb4db321ee956ecbc4776d79b4a7b8`, is the Samsung port credited by
  1Root-S26. Its MIT notice is retained in `LICENSE-GSMCHEN`.
- **woshigenm/CVE-2026-99491**, commit
  `fbcf84ccb2c3e94cbe9cb5460a8e40b17c46f6ee`, and the public kernel fix
  `ef32877368a7013c060ef6bd03a30b6da2fe0c41` were used to verify the
  vulnerability description: a Wacom sibling-device `touch_input`
  use-after-free reachable through `/dev/uhid` from the Android shell domain.
  No file is imported directly from that separate reference checkout.

The first four runtime profiles are copied byte-for-byte from 1Root-S26 v1.2.
Only profiles for the S26 Ultra family supported by RMGU are bundled. A profile
is selected by the complete `uname -r` value, never by a model name or a
three-part kernel version.

For issue #94, `S9480ZCU6BZL1.profile` is extracted from the reporter-supplied
FROOT 1.1 APK (`com.froot.app`, SHA-256
`e835964eded7b371808eaf1e8cc80f846e82fa846001e45f3608e301c5fc1136`). Its
`assets/cve99491/payload.sh` explicitly uses CVE-2026-99491, not DirtyFrag. The
profile has SHA-256 `241288432ca6531bef97114dce0a5f479b87bd413f34cc33ae1bb9dff3ee3cf4`
and says `tested=0`, so it is an unverified candidate requiring RMGU device
validation. FROOT's executable, OneSU module, symbol table and manager flow are
not imported.

## RMGU adaptations

- `exp.c`: `main()` calls `ksu_materialize()` before `exploit_main()`. The
  preflight is idempotent, so the later upstream call remains harmless. This
  prevents a missing profile, wrong kernel, unknown backend or previous DFRoot
  marker from reaching any exploit action. The default `ROOTW` branch also
  rejects a zero or noncanonical credential pointer before any Defex or
  credential write, and a rejected pointer takes another window inside the
  same twelve tries instead of ending the boot. Upstream's later `!cred`
  guard was unreachable on that branch. The cred-debug `puts` is grouped
  with its intended `if`, and three unused locals are removed; these
  warning fixes do not change the exploit operations.
- `hold.c`: one unused local is removed, and the optional diagnostic marker is
  namespaced as `rmgnext-cve99491-hold.marks` and registered with RMGU cleanup.
  No hold/race operation is changed.
- `rmgu_endgame.c` replaces `endgame_s26u.c` and `native/ko_patch.c`. It checks
  the required profile and exact kernel, selects `RMGU_FLAVOR`, and loads the
  matching embedded DFRoot bridge with `finit_module`, falling back to
  `init_module`. `ENODEV` is recognized as the bridge's intentional successful
  unload after starting its userspace command.
- `ko_images.S` embeds RMGU's existing five
  `dirtyfrag-android16-6.12-<flavor>.ko` files unchanged, plus
  `dirtyfrag-android15-6.6-kernelsu.ko` unchanged for the Linux 6.6 S26 FE
  candidate. `rmgu_endgame.c` selects bridges by `uname -r` series: `6.12.*`
  keeps the five per-flavor bridges unchanged; `6.6.*` only accepts the
  `kernelsu` flavor and uses the 6.6 bridge, refusing other flavors before any
  exploit action. The selected staged daemon and all marker, module
  wipe/disable, image protection, manager, verification and SusFS behavior
  remain the existing RMGU implementation.
- `exp.c` live trace record filters use the profile size fields
  (`INPUT_DEV_REQ`, `INPUT_DEV_ALLOC`, `CRED_REQ`, `CRED_ALLOC`,
  `SIGNAL_STRUCT_SIZE`) instead of compiled-in 6.12 literals (`1592`, `2048`,
  `0xb8`, `0xc0`, `1120`). Every bundled 6.12 profile declares exactly those
  literal values, so 6.12 behavior is unchanged while 6.6's `input_dev`
  (`input_dev_req=1632`) and `signal_struct` (`signal_struct_size=1136`)
  allocations can be matched. Upstream 1Root-S26 made the same parameterization
  after v1.2 for its non-S948 profiles.
- The executable requires `CVE99491_PROFILE` and `RMGU_FLAVOR`. It refuses the
  upstream compiled `unknown` fallback offsets.
- The parent waits for the existing `/dev/dfm0`, `/dev/dfm1` or live-backend
  result. `DfRunner` retains verification, including its grant-free native
  probe and previously authorized `su` fallback.

## Deliberately not imported

- `ksu_module.bin`, the pinned OneSU driver, OneSU manager downloads and the
  `ko-syms.txt` files.
- 1Root's APK, UI, `ExploitController`, Shizuku wrapper, manager-specific daemon
  installation and automatic soft-reboot behavior.
- `endgame_s26u.c`, `ko_patch.c`, `run.sh`, and the non-S948 experimental
  profiles.

RMGU's separate Soft reboot and Samsung DeX/composer recovery code is not
called by this native endgame. Root before first unlock remains DirtyFrag-only
because CVE-2026-99491 needs a live shell-domain Shizuku service; the ordinary
root-on-boot flow can wait for that service through the cached profile's
`prefersShellTransport` policy.

## S26 FE `S741BXXS4AZL2` candidate (issue #113)

- Model `SM-S741B` (`r14s`), build `S741BXXS4AZL2`, kernel
  `6.6.127-android15-8-abogkiS741BXXS4AZL2-4k`, `#1 SMP PREEMPT Wed Dec  2 05:16:38 UTC 2026`,
  Android 17 (SDK 37), December 5, 2026 patch. DirtyFrag (CVE-2026-43284) is patched
  at `2026-11-05` and excluded for this identity.
- Derived and cross-checked offline against official Samsung FUS `SM-S741B` `EUX`
  `S741BXXS4AZL2` `boot.img` (package
  `SM-S741B_1_20261202175841_s9mqgstfgd_fac.zip.enc4`, AP entry
  `AP_S741BXXS4AZL2_S741BXXS4AZL2_MQB118063297_REV00_user_low_ship_META_OS17.tar.md5`,
  uncompressed `boot.img` SHA-256
  `2c5418778c1da0b76b5efaee80f32053ac0b53bb9d5c46fd431dbfd1486f72e7`). Its kernel
  banner is the exact string above.
- BTF on that image confirms `sizeof(cred)=184` with `uid` 0x08 through `cap_ambient`
  0x50 matching the profile, `sizeof(signal_struct)=1136`, `input_dev` `size=1632`,
  `evbit` 0x28, `swbit` 0xc8, `sw` 0x1d0, `num_vals` 0x608, `max_vals` 0x60c, `vals`
  0x610, `selinux_state.enforcing` at offset 0, and trace record offsets
  (`call_site` 8, `ptr` 16, `bytes_req` 24, `bytes_alloc` 32; `trace_entry.pid` 4).
- Kallsyms/disassembly on that image confirm: `input_allocate_device`
  (`0xffffffc080bc5700`) loads size `0x660` (1632) and calls `kmalloc_trace` at
  `0xffffffc080bc5720`, returning at `site_slide_input` `0xffffffc080bc5724`;
  `prepare_creds` (`0xffffffc0800e51a8`) calls `kmem_cache_alloc` at
  `0xffffffc0800e51c4`, returning at `site_cred` `0xffffffc0800e51c8`; and
  `site_paranoid` is `sysctl_perf_event_paranoid` (`0xffffffc08233b3b4`, with
  `sysctl_perf_event_mlock` at `+4`), `addr_selinux_state` is `selinux_state`,
  `addr_kptr_restrict` is `kptr_restrict`, `addr_kdp_enable` is `kdp_enable` and
  `addr_creds_hash` is `creds_fast_hash`.
- Uses the KernelSU flavor only (`df/ksud` contains `android15-6.6_kernelsu.ko` and
  the embedded 6.6 bridge runs `ksud late-load --package-name me.weishu.kernelsu`),
  with `tested=0` until confirmed on RMGU on the phone.

## Build and verification

`tools/build_cve99491.py` builds a static AArch64 Android executable with the
pinned Android NDK and writes `app/src/main/assets/cve99491/exploit` plus
`provenance.json`. The provenance records every imported source, runtime
profile and embedded bridge hash. `--check` verifies the recorded inputs and
output without an NDK. `tools/test_cve99491_host.py` additionally checks the
ELF, all five embedded bridge images, exact profile inventory, early preflight
and removal of the OneSU/reboot endgame.
