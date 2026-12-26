# Galaxy Z Fold 7 experimental DirtyFrag candidate

[Issue #92](https://github.com/xorpix/Root-My-Galaxy-Ultra/issues/92) reports a
successful DirtyFrag temporary root on the following exact device:

| Field | Recorded value |
|---|---|
| Model | `SM-F966B` |
| Device codename | `q7q` |
| Firmware | `F966BXXSECZK2` |
| Kernel | `6.6.127-android15-8-p372788d-abogkiF966BXXSECZK2-4k` |
| Android / API | Android 17 / API 37 |
| ABI / page size | `arm64-v8a` / 4096 bytes |

The supplied run reached `ksud start: SUCCESS` through the SHIVAMXD DirtyFrag
wrapper. That is evidence for the exploit on this kernel, not validation of
RMGU's bridge, backend, manager or application.

## Candidate scope

RMGU generates one DirtyFrag profile for this exact identity. It uses the
existing `df/ksud` daemon from diabl0w, which already contains an Android 15 /
6.6 KernelSU driver. The Android 15 / 6.6 DFRoot bridge is rebuilt from the
current vendored source with RMGU's staging command and symbol-size guard.

- **KernelSU is the only offered backend.** The other four backend daemons
  currently contain only Android 16 / 6.12 drivers and are not offered.
- Other Fold 7 models, firmware releases and kernel prebuilts are not implied
  to work. Each needs its own review before being enabled.
- SusFS and CVE-2026-99491 are not part of this candidate.
- Manager/UAPI compatibility and module behavior still need device validation.

## Validation

Start from a full reboot, select KernelSU and make one DirtyFrag attempt. Do
not retry in the same boot after a failure. Record the first complete RMGU
log, the KernelSU manager result and `su -c id` if root becomes active. If the
phone freezes or reboots, capture `/proc/last_kmsg`, pstore or an `adb
bugreport` afterward.

A successful result validates only `SM-F966B / F966BXXSECZK2` with the
recorded kernel. It does not validate other Fold 7 builds or the other four
backends.
