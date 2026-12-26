# Documentation

Start with the [project overview](../README.md) for the Galaxy S26, S26+
and S26 Ultra. The [device guide](S26-ULTRA-SUPPORT.md) lists regional
model names and distinguishes automated checks from on-device results.

[Version 1.5.6](release-notes/1.5.6.md) is the first stable release to
recognize the Exynos Galaxy S26 and S26+. Exynos support is experimental.
On-device testing is pending for both phones on both chipsets.

Compare [release channels](../README.md#release-channels) or browse the
[published builds](https://github.com/xorpix/Root-My-Galaxy-Ultra/releases).

## Guides and repository references

| Topic | Reference |
|---|---|
| Device support and validation scope | [Galaxy S26 series support](S26-ULTRA-SUPPORT.md) |
| Galaxy Z Fold 7 experimental candidate | [Scope and validation](FOLD7-SUPPORT.md) |
| CVE-2026-99491 route | [Integration, safety and validation](cve-2026-99491.md) |
| Before-unlock setting | [Root before first unlock](root-before-unlock.md) |
| Download Mode helper | [D2 helper guide](d2-fix.md) |
| Translations | [Localization](localization.md) |
| Contributions and offline checks | [Contributing](../CONTRIBUTING.md) |
| Automation responsibilities | [Workflow guide](../.github/WORKFLOWS.md) |
| Current bundled-component records | [Backend index](../backends/README.md) |
| SukiSU Nova | [Integration record](sukisu-backend.md) |
| KowSU | [Integration record](kowsu-backend.md) |
| Backend automation reference | [Backend workflow documentation](../tools/backend-refresh/README.md) |
| Checked-in release notes | [Release notes directory](release-notes/) |

## Historical evidence

Dated reports describe particular source revisions, builds or device tests.
Use their recorded scope and hashes when interpreting a result. Current bundle
identities come from the manifests under `backends/`.

The existing filenames remain stable so links from issues, releases and build
records continue to work. In particular, `.patch`, `.commit` and JSON receipts
beside a report are part of its evidence.

| Area | Records |
|---|---|
| Backend reviews | [31 October history review](archive/kowsu-history-review-20261031.md), [10 November](archive/backend-refresh-review-20261110.md), [12 November](archive/backend-refresh-review-20261112.md), [15 November](archive/backend-refresh-review-20261115.md) |
| Native maintenance | [3 November](susfs-repairs-20261103/), [22 November](susfs-maintenance-20261122/), [27 November](susfs-maintenance-20261127/) |
| Earlier native validation | [8 November module view](susfs-modules-show-20261108/), [8 November NoMount compatibility](susfs-nomount-hiding-20261108/), [9 November lock repair](susfs-lock-fix-20261109/), [10 November BTI report](susfs-bti-fix-20261110/), [10 November redirect report](susfs-redirect-fix-20261110/) |
| Boot and recovery reports | [1.2.14 wait behavior](archive/boot-root-speed-test.md), [13 November recovery](archive/boot-root-recovery-20261113.md), [14 November report](archive/fast-boot-20261114.md) |
| Recorded device candidates | [Device candidate directory](device-candidates/) |
| Repository maintenance | [Maintenance records](archive/maintenance/) |

Build success and device validation are recorded separately. A report for one
backend or phone does not establish testing of every backend or regional model.
