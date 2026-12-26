<a id="s26-ultra-family-support"></a>

# Galaxy S26 series support

**Root My Galaxy Ultra** covers the Galaxy S26, S26+ and S26 Ultra.
Stable releases have included the Snapdragon S26 and S26+ since
[1.5.5](release-notes/1.5.5.md) and the Exynos variants since
[1.5.6](release-notes/1.5.6.md). **Exynos support is experimental.**

On-device testing is still pending for the S26 and S26+ on both chipsets.
The Ultra reports below apply only to the models and builds they name.

## Eligibility

The app checks the model and device codename together. Regional suffixes
and dual-SIM names can vary. A model number alone does not identify the
chipset.

| Phone | Model prefix | Device codename | Japanese carrier names |
|---|---|---|---|
| Galaxy S26 | `SM-S942` | `m1q` (Snapdragon), `m1s` (Exynos) | `SC-51G`, `SCG36` |
| Galaxy S26+ | `SM-S947` | `m2q` (Snapdragon), `m2s` (Exynos) | `SC-52G`, `SCG38` |
| Galaxy S26 Ultra | `SM-S948` | `m3q` | `SC-53G`, `SCG37` |

The app checks the following requirements separately from model recognition.

| Field | Requirement |
|---|---|
| Manufacturer | Samsung |
| Architecture / ABI | aarch64 / arm64-v8a |
| Page size | 4096 bytes |
| Android SDK | API 36 or newer |
| Kernel | Full GKI release in the android16 / Linux 6.12 family |
| Firmware incremental | Non-empty, captured from the running phone |

The app accepts regional model numbers with a one- or two-character suffix
and an optional `/DS`. Samsung's [Japanese device manuals](https://www.samsung.com/jp/support/mobile-devices/how-to-check-galaxy-online-manual/)
list SC-53G and SCG37 as S26 Ultra carrier models.
Samsung's [Knox device list](https://www.samsungknox.com/en/knox-platform/supported-devices/knox-device-attestation)
documents additional regional names.

The Android generation in the **kernel release** selects the native bridge.
Android 17 user space can still run an android16 / Linux 6.12 kernel. The SDK
number alone must not select an android17 / Linux 6.18 blob. Other kernel
families and 16 KB pages need matching bridges and backend builds before use.

The exact SM-S948B / S948BXXS4AZHL identity continues to select M3Q/GhostLock
with Shizuku. [CVE-2026-99491](cve-2026-99491.md) is offered when `uname -r` is
one of the eight recorded releases, or another family variant whose GKI prebuilt
matches (`p84ec37b` on December One UI 9.0, `p89c1a0b` on the Hong Kong/Taiwan
BZL3 candidate, `p79489ee` on One UI 9.5 Beta 3,
`pbf4a183` on the issue #94 Hong Kong BZL1 candidate, or the Exynos
`pc8e829d`/`pef2bbf9` candidates).
The [profile guide](cve-2026-99491.md) records the status of each build. DirtyFrag remains an explicit
alternative there and is still the only method on every other eligible
identity, including a different GKI prebuilt.

For eligible DirtyFrag devices and the exact AZHL identity, the Install button
opens the installer without the extra install confirmation. The backend
chooser still records a choice before installation. Explicit selections from other
sources or profiles that do not match the device retain the confirmation and
mismatch dialogs. Required permission, reboot and destructive-action prompts remain.
These presentation changes do not change eligibility, profile validation or
payload integrity checks.

## Profiles and payload integrity

- The recorded BZIG and BZID entries retain their existing IDs and inventory facts.
- Other eligible devices receive one generated profile per backend. Each records
  the actual model, device, incremental, full kernel release, SDK, ABI and pages.
- Profile IDs hash an ordered representation of those fields. They are stable
  across launches and change when the firmware or kernel identity changes.
- Generated profiles reuse the closed APK catalog's backend paths, versions,
  checksums, native marker and execution policy. Remote feeds cannot replace them.
- CVE profiles substitute only the exploit artifact and route policy. An
  exact release uses its pinned profile even when the firmware incremental
  differs (SM-S948U1 `S948U1UES7BZL5` on the `S948USQS7BZL5` kernel). Another family uname with the same
  GKI prebuilt reuses that prebuilt's offsets and rewrites `release=` to the
  phone's uname while staging. A different prebuilt does not receive these
  offsets. The selected daemon and DFRoot bridge stay the same; the native
  executable and canonical profile bytes stay hash-pinned.
- Staging rebuilds the current profile and compares every field before writing
  the daemon. Cached selections from another model, firmware or kernel are refused;
  a fresh run resolves the new device identity.
- Runs log the actual model, incremental and full kernel release before staging.
  Settings and recovery use the same family eligibility decision as installation.

The weekly refresh updates the shared backend hashes and retains the recorded
catalog profiles. It also preserves the CVE exploit, runtime profiles and native
source byte-for-byte. New regional firmware does not require a catalog edit; a
new kernel family still requires matching native builds.

## Validation

<a id="changes-since-154"></a>

### Validation by model

- **Snapdragon Galaxy S26 and S26+.** CI build 185 introduced these models
  ahead of stable 1.5.5. Automated tests cover model recognition.
- **Exynos Galaxy S26 and S26+.** CI build 186 introduced these variants
  ahead of stable 1.5.6. The release passed automated checks. `SM-S942N`
  (`S942NKSU7ZZLF`, `pef2bbf9`) was then validated with SukiSU Nova on CI 203:
  the touch-descriptor exploit, guarded DFRoot handoff and RKP backend path
  reached `ROOT DONE`. The earlier bugreport had localized the remaining
  watchdog to a `stop_machine` syscall-table patch. Exynos `s5e9965` now uses
  the existing RKP kprobe path instead of direct `patch_text` writes. Other
  Exynos models, the other four backends and SusFS still need device validation.
- **Galaxy S26 Ultra.** The US unlocked model (`SM-S948U1`) received a
  recognition fix tracked in [issue #97](https://github.com/xorpix/Root-My-Galaxy-Ultra/issues/97).
  The Hong Kong/Taiwan `S9480ZHS6BZL3` profile was validated on SM-S9480 with
  CI 199 in [issue #98](https://github.com/xorpix/Root-My-Galaxy-Ultra/issues/98).
  The Hong Kong build in [issue #94](https://github.com/xorpix/Root-My-Galaxy-Ultra/issues/94)
  remains a candidate pending device validation.

The S26 and S26+ still need separate results for the app, manager, modules
and SusFS on each chipset.

For reports, include the [release channel](../README.md#release-channels),
build number and firmware. A successful build or a report from another
project alone cannot confirm behavior on your phone.

### CVE-2026-99491 profiles

[Issue #91](https://github.com/xorpix/Root-My-Galaxy-Ultra/issues/91) links a
community utility that reports One UI 9.5 Beta 3 working through
CVE-2026-99491. RMGU ports that exploit with early kernel/profile validation,
a null-credential guard and the existing five backend daemons. The
[route guide](cve-2026-99491.md) lists the eight recorded kernel releases, the
GKI prebuilts, the artifact hash and the
remaining device-validation requirements.

This integration is source- and host-qualified separately from phone testing.
The upstream utility's result does not prove RMGU's bridge or any RMGU backend
on a phone. Before-unlock remains DirtyFrag-only because the new exploit needs
Shizuku; ordinary root-on-boot can wait for Shizuku through the cached route.

### One UI 9.5 beta

[Issue #68](https://github.com/xorpix/Root-My-Galaxy-Ultra/issues/68#issuecomment-7194900395)
reports working DirtyFrag/KernelSU on SM-S948B with One UI 9.5 / Android 17.
The screenshots show build `CP4A.261205.008.S948BXXU6ZZKN` and kernel
`6.12.69-android16-6-p97fef15-abogkiS948BXXU6ZZKN-4k`.
The KernelSU manager displays a working LKM backend, version `32687-5`.
The [recorded screenshot observations](device-candidates/SM-S948B-ZZKN.json)
separate these visible fields from the requirements used by automated fixtures.

The existing family route already recognizes this kernel. One UI's version
label does not select a different exploit, native bridge or SusFS binary.
This historical report concerns the Ultra. It provides no hardware results
for the S26 or S26+.
Regression coverage checks all five backend choices, full firmware/kernel
binding, refusal of pre-beta profiles, SusFS eligibility and renewal of an
existing root-on-boot policy after a verified manual run.

The SM-S948B screenshot identity is reported evidence. Other regional beta
identities in tests are synthetic fixtures. The report does not include an
RMGU run log, a superuser-shell transcript or a SusFS result and does not verify
every regional device or this release's backend revisions on a phone.
After updating firmware, perform a fresh manual root run before relying on
automatic root restoration.

### One UI 9.5 Beta 2

[XDA post #885](https://xdaforums.com/t/i-released-a-temporary-kernelsu-root-launcher-for-the-korean-galaxy-s26-ultra-sm-s948n-azg3-firmware.4798629/page-45#post-90841907) by Aiaail, posted on 2 December 2026,
reports that root still works on Beta 2, described as the 5 December update.
The [attached KernelSU screenshot](https://xdaforums.com/attachments/1000023387-jpg.6417684/)
shows these details:

| Field | Screenshot observation |
|---|---|
| Device | Samsung Galaxy S26 Ultra / `m3q` |
| Firmware | `S948BXXU6ZZKU` (SM-S948B family) |
| Android build | `CP4A.261205.008.S948BXXU6ZZKU`; Android 17 in the fingerprint |
| Kernel label | `android16` / Linux `6.12.69`, with a `-4k` suffix |
| Manager | `samsung-v2.2 (32687-5)` |
| Backend status | KernelSU working, LKM, jailbreak mode |

This records a community result for the displayed identity. The report does not
identify the RMGU APK version or provide an RMGU run log or SusFS result; it does
not validate the other bundled backend revisions or regional variants.
Firmware recognition remains automatic under the existing family rule.

### November firmware

The 1.4.0 November coverage includes the official Korean SM-S948N /
S948NKSS6BZK1 kernel identity:
`6.12.69-android16-6-p342046c-abogkiS948NKSS6BZK1-4k`.
Its offline boot-image check was recorded on 9 November 2026. Regional model
tests use synthetic November identities to verify selection of all five
backends, exact identity binding and rejection of profiles from the previous
firmware. These fixtures are not inventories of regional firmware releases.
SusFS checks cover the same November family through its shared bundle.

The maintainer reports multiple DFRpot successes on November firmware. These
reports support using the existing route; they do not establish hardware
validation of this RMGU build or every regional backend. No date cutoff or
per-firmware allowlist is added. The November tests refer to the module bundled at that time.

Host tests cover regional/carrier names, all five backend choices, immutable
payload staging, generated profile/cache round trips, changed-firmware refusal,
unsupported hardware/kernel rejection and the known AZHL/recorded DF routes.
These checks do not run the exploit or establish hardware compatibility.

On each new model/build, begin from a full reboot, choose one backend and run
from Home with modules disabled. Export the run history, confirm the selected
backend and the UAPI its matching manager reports, and check a superuser shell.
Test ordinary root first, then modules and root-on-boot. Fully reboot before
another backend or a retry. Report the complete model/firmware/kernel identity
with the logs if bootstrap or backend loading fails.

A manufacturer mitigation can block DirtyFrag even when the family matches.
DFRoot success is useful device evidence, but RMGU's particular backend driver
and daemon still need verification on that vendor kernel.
