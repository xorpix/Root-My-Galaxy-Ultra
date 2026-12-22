<div align="center">

<img src="docs/assets/app-icon.png" width="104" alt="Root My Galaxy Ultra app icon" />

# Root My Galaxy Ultra

**Temporary root for the Samsung Galaxy S26 series (Snapdragon only).**

![Android 16+](docs/assets/readme/android.svg?v=2)
![Galaxy S26, S26+ and S26 Ultra](docs/assets/readme/device.svg?v=3)
[![Apache 2.0 license](docs/assets/readme/license.svg?v=2)](LICENSE)
[![Repository checks](docs/assets/readme/repository-checks.svg?v=2)](https://github.com/xorpix/Root-My-Galaxy-Ultra/actions/workflows/repository-checks.yml)

[![Download latest release](docs/assets/readme/download.svg?v=2)](https://github.com/xorpix/Root-My-Galaxy-Ultra/releases/latest)

[![Documentation](docs/assets/readme/documentation.svg?v=2)](docs/README.md) &ensp;
[![Release notes](docs/assets/readme/release-notes.svg?v=2)](https://github.com/xorpix/Root-My-Galaxy-Ultra/releases) &ensp;
[![Report an issue](docs/assets/readme/issue.svg?v=2)](https://github.com/xorpix/Root-My-Galaxy-Ultra/issues/new?template=bug_report.yml) &ensp;
[![Contributing](docs/assets/readme/contributing.svg?v=2)](CONTRIBUTING.md)

</div>

> [!NOTE]
> **Galaxy S26 and S26+** support was added after 1.5.4 and still needs
> testing on physical phones, including the experimental Exynos variants.
> See [release channels](#release-channels) for the builds that include these changes.

> [!WARNING]
> A root attempt can freeze or reboot the phone. Begin from a full reboot and
> reboot again after a failed or uncertain attempt. Keep a backup of important data.

Root is lost after a full reboot; activate it again through the app or enable
optional automatic restoration, including
[root before first unlock](docs/root-before-unlock.md) on supported DirtyFrag setups.

<a id="-highlights"></a>

## Highlights

| Feature | Description |
|---|---|
| **Temporary root, on demand** | Re-activate after any reboot from the app — or automate it. |
| **Five backends** | KernelSU · KernelSU-Next · BakaSU · KowSU · SukiSU Nova, one per boot. |
| **SusFS integration** | One shared module, with compatibility checked separately on each device. |
| **Fully offline payloads** | Every root payload ships inside the APK. |
| **Boot automation** | Optional root-on-boot and root-before-first-unlock. |
| **Updates** | The app checks for stable releases. Development builds are marked as prereleases. |

<a id="-contents"></a>

## Contents

- [Release channels](#release-channels)
- [Device and kernel support](#device-support)
- [Getting started](#getting-started)
- [Backends and manager apps](#backends)
- [SusFS and automatic app protection](#susfs)
- [Payloads, settings and recovery](#settings)
- [Troubleshooting](#troubleshooting)
- [Automatic backend updates](#updates)
- [Build from source](#build)
- [Screenshots](#screenshots)
- [Credits and source notes](#credits)

## Release channels

The download button and the in-app update check use the
[latest stable release](https://github.com/xorpix/Root-My-Galaxy-Ultra/releases/latest).
The `main` branch can include changes that have yet to ship.

The [1.5.5 notes](docs/release-notes/1.5.5.md) cover two changes since 1.5.4.

- **CI build 184** corrected recognition of the US unlocked Galaxy S26 Ultra
  (`SM-S948U1`, [#97](https://github.com/xorpix/Root-My-Galaxy-Ultra/issues/97)).
- **CI build 185** added the Snapdragon Galaxy S26 and S26+.

[CI prereleases](https://github.com/xorpix/Root-My-Galaxy-Ultra/releases) can
share a version number with a stable APK. Include the CI build number or commit
when reporting a problem.

<a id="device-support"></a>
<a id="-device-and-kernel-support"></a>

## Device and kernel support

The model and device codename must match. The same model prefix can appear
on phones with different chipsets.

| Samsung model | Snapdragon codename | Validation |
|---|---|---|
| Galaxy S26 | `m1q` | On-device testing pending |
| Galaxy S26+ | `m2q` | On-device testing pending |
| Galaxy S26 Ultra | `m3q` | Results vary by firmware and backend |

The [device support guide](docs/S26-ULTRA-SUPPORT.md) lists regional names,
carrier variants and the evidence for each reported result. All three models
require `arm64-v8a`, an `aarch64` kernel and **4 KB pages**.

| Model / build | Kernel requirement | Root method | Shizuku required for rooting |
|---|---|---|---|
| SM-S948B / `S948BXXS4AZHL`, Android 16 / API 36 | Exact recorded AZHL kernel | M3Q / GhostLock | Yes, running as shell through wireless debugging |
| S26 family regional and carrier variants, Android API 36 or newer | `android16` / Linux `6.12` GKI family | DirtyFrag | No |
| December One UI 9.0 and One UI 9.5 Beta 3, plus family unames on the same GKI prebuilt | `p84ec37b` or `p79489ee` in the [CVE profile guide](docs/cve-2026-99491.md) | CVE-2026-99491 | Yes, running as shell through wireless debugging |
| Hong Kong SM-S9480 / `S9480ZCU6BZL1` | Exact `pbf4a183` kernel in the CVE guide; candidate pending device validation | CVE-2026-99491 | Yes, running as shell through wireless debugging |

DirtyFrag selects the shared helper and matched backend payloads by kernel family.
It automatically creates profiles containing the phone's actual model, firmware,
full kernel release, SDK, ABI and page size; a firmware whitelist is not required.
The recorded BZIG and Canadian BZID entries keep their existing profile IDs.
Five recorded kernel releases offer [CVE-2026-99491](docs/cve-2026-99491.md)
with Shizuku and RMGU's existing five backend daemons. It is the default on
December One UI 9.0 (`p84ec37b`), One UI 9.5 Beta 3 (`p79489ee`) and the issue #94
Hong Kong BZL1 candidate (`pbf4a183`), including other S26 family unames that
share the corresponding prebuilt. DirtyFrag remains an explicit alternative on
those kernels. Nearby or unknown kernels keep DirtyFrag.

> [!IMPORTANT]
> **Device recognition alone cannot confirm compatibility.** A firmware update
> can change the result. The [device reports](docs/S26-ULTRA-SUPPORT.md#validation)
> for November firmware and the One UI 9.5 betas refer to specific Ultra builds.

Recorded identities and artifact checksums are in the
[AZHL catalog](app/src/main/assets/azhl/catalog.json),
[DirtyFrag catalog](app/src/main/assets/df/catalog.json) and
[CVE payload provenance](app/src/main/assets/cve99491/provenance.json).

<a id="-getting-started"></a>

## Getting started

1. Install the APK from this repository's releases and open it.
2. Check the model and kernel shown on Home against the support requirements above.
3. Choose a backend under **Settings → Root Management → KernelSU flavour**.
4. Follow the instructions for your firmware below.
5. Open the matching manager and confirm it reports the backend as working.
   Grant **Root My Galaxy Ultra** superuser access when requested so its
   post-root and recovery actions can run.

### AZHL — M3Q / GhostLock

Start from a full reboot. Start Shizuku using **wireless debugging**, then grant
Root My Galaxy Ultra permission to use it. This path needs Shizuku running as
the Android shell user, not a root-started Shizuku service.

Start the root run from Home. The app waits until at least **three minutes
after boot** before launching the payload; a longer configured settle time
still applies. It prevents another app-level M3Q launch in the same boot.
After a failure, perform a full reboot before trying again.

<a id="s26-ultra-variants--dirtyfrag"></a>

### DirtyFrag

Start from a full reboot, choose the backend and start the root run from Home.
**Shizuku and wireless debugging are not needed for this root method**, and
the AZHL three-minute settle requirement does not apply.

Wait for the result, then confirm the backend is working in its manager.
A failure or timeout needs a full reboot before another attempt.

<a id="s948-kernels-on-a-tested-gki-prebuilt--cve-2026-99491"></a>

### CVE-2026-99491

Start from a full reboot. Start Shizuku through **wireless debugging** as shell
UID 2000 and grant RMGU access. The [CVE guide](docs/cve-2026-99491.md)
distinguishes recorded builds from candidates awaiting device validation.
The run uses the same backend, module controls, verification and recovery flow as DirtyFrag.
Before-first-unlock remains DirtyFrag-only and is hidden where CVE is the default.

<a id="backends"></a>
<a id="-backends-and-manager-apps"></a>

## Backends and manager apps

The current source bundles these driver/daemon pairs:

| Backend | Driver / UAPI | Manager sources |
|---|---|---|
| KernelSU | `32776 / 7` | [Manager APK (ZIP)](https://nightly.link/tiann/KernelSU/actions/runs/50732644091/manager.zip) · [Official build](https://github.com/tiann/KernelSU/actions/runs/50732644091) |
| KernelSU-Next | `33767 / 7` | [Manager APK (ZIP)](https://nightly.link/KernelSU-Next/KernelSU-Next/actions/runs/50348807581/manager.zip) · [Official build](https://github.com/KernelSU-Next/KernelSU-Next/actions/runs/50348807581) |
| BakaSU | `35348 / 7` | [Manager APKs (ZIP)](https://nightly.link/Baka-SU/BakaSU/actions/runs/50606809995/Manager-release.zip) · [Official build](https://github.com/Baka-SU/BakaSU/actions/runs/50606809995) |
| KowSU | `32803 / 7` | [Manager APK (ZIP)](https://nightly.link/KOWX712/KernelSU/actions/runs/50653182071/manager.zip) · [Official build](https://github.com/KOWX712/KernelSU/actions/runs/50653182071) |
| SukiSU Nova | `35204 / 7` | [Manager APK](https://codeberg.org/zako_nya/SukiSU/releases/download/manager-ci/SukiSU_Nova_v3.0.0-r1_35201-arm64-v8a-release.apk) · [Official build](https://codeberg.org/zako_nya/SukiSU/releases/tag/manager-ci) |

Download the ZIP, extract it, and install the APK. For BakaSU on a Samsung phone,
choose the APK ending in `-arm64-v8a-release.apk` from the archive.
SukiSU Nova's link is the arm64 APK itself, from its Codeberg release.
These official upstream development builds are verified against each backend's UAPI.
A manager build number can differ from the bundled driver version.
The weekly backend build prefers managers from its selected source revisions;
otherwise it verifies a current UAPI-compatible official manager or retains
the previous verified link, with a warning in the workflow summary.
GitHub downloads use [nightly.link](https://nightly.link/)
to retrieve the original artifacts without a GitHub login; **Official build**
opens their upstream source and artifact records. GitHub artifacts can expire.

These are pinned upstream development revisions with Samsung compatibility
changes. [Backend documentation](backends/README.md) contains the exact source
revisions, checksums, build instructions and validation limits.
See [KowSU integration](docs/kowsu-backend.md) and
[SukiSU Nova integration](docs/sukisu-backend.md) for their manager and bridge details.
SukiSU Nova's matched driver and daemon are in the published 1.4.16 app.
They have not been confirmed on a phone.

The app's manager controls open the manager download or its release page.
SukiSU Nova uses Codeberg's Manager CI release. The other managers use official
GitHub downloads, including a selected release through **Manager version control**.
Complete the download and Android installation prompts yourself. Manager APKs are
separate from the bundled root payloads.

> [!IMPORTANT]
> **Use a manager matching the UAPI shown for its backend.** A release tag such as
> `v4.2.0-rc3` or `v3.4.0` alone does not establish compatibility; check the UAPI
> number shown by the manager. The existing release picker may still offer a
> manager with an older UAPI. Use the verified compatible manager downloads in the
> table above for these development snapshots.

- **Use one backend per boot.** Fully reboot before activating a different one.
  Switching backends may disable existing modules; re-enable compatible modules
  in the selected manager afterwards.
- **A manager update does not replace the loaded driver.** A newer manager build
  number alone does not mean the driver is broken.
- To use a driver included in a newer Root My Galaxy Ultra APK, update the app,
  fully reboot, then activate root again. Matching UAPI numbers alone do not
  guarantee every manager or module feature works.

<a id="susfs"></a>
<a id="&#xfe0f;-susfs-and-automatic-app-protection"></a>

## SusFS and automatic app protection

After activating root, grant Root My Galaxy Ultra superuser access in your manager,
then enable SusFS in the app. The app ships one shared module.
The new S26 and S26+ entries still need independent SusFS testing.
The basic target is an ARM64 Android 16 / Linux 6.12 kernel with 4 KB pages.

The app verifies the shared bundle's module and helper checksums. The loader
resolves symbols from the running kernel, and activation is confirmed through the
live SusFS API. A partial or already active module is never loaded again.
Removing the firmware allowlist permits an attempt on other matching builds;
it does not mean each regional kernel has been tested or that its ABI is identical.
DirtyFrag root compatibility is checked independently.

The module filter also covers NoMount for non-root readers. Its root view stays
visible so NoMount's installer can distinguish its driver from built-in support.
See the [NoMount compatibility notes](docs/susfs-nomount-hiding-20261108/README.md)
for the exact scope and validation status.

[Automatic app protection](docs/archive/susfs-priority-filter-20261030.md) manages its app
selection from the root manager's grants. See the
[1.3.4 repair report](docs/susfs-repairs-20261103/README.md) for the tested safety
and lifecycle fixes, validation and remaining limits. The complete native
[source archive](backends/susfs/source.tar.gz),
[Git commit record](backends/susfs/source.commit) and
[build manifest](backends/susfs/build-manifest.json) are kept together.

<a id="settings"></a>
<a id="&#xfe0f;-payloads-settings-and-recovery"></a>

## Payloads, settings and recovery

The supported root payloads and backend daemons are **included in the APK**.
Rooting does not download them from a remote feed. “Included” or “Offline” refers
to these local files; it does not mean the phone has lost its internet connection.
Downloading app or manager updates still needs internet access.

Useful controls in Settings:

| Setting | Purpose |
|---|---|
| Disable KSU modules | Start with modules disabled when investigating a module problem. |
| Reset all root state before loading | Destructive recovery option. AZHL clears the contents of `/data/adb`; the DirtyFrag/CVE bridge clears installed and pending modules. Leave it off for normal rooting. |
| Protect image partitions | Enabled by default. Requests read-only protection for image partitions after root; it can block image flashing and boot-patching operations. |
| Recovery Management | Module reload and framework/reboot actions for an already rooted session. A framework restart does not replace the full reboot required for a fresh attempt or backend change. |
| Keep Odin reachable | Helps keep Download Mode available with a screen lock. An optional signed helper runs automatically after one-time root setup, independently of root on boot. [Setup guide](docs/d2-fix.md). |
| Root on boot | Optional automation. Establish a working manual setup first; Android background-service restrictions and transport availability can prevent automatic startup. |
| Root before first unlock | Restore root at the first PIN/password screen using the activated boot helper. Requires Root on boot and a previously verified bundled DirtyFrag setup. Configured SusFS and the module soft restart can also run before unlock. [Setup guide](docs/root-before-unlock.md). |

The **Shizuku start token** is optional and only applies to Shizuku builds that
support authenticated start requests. It must be the actual token from that
Shizuku build. Leave it unset for ordinary manual startup or when you do not use
that feature.

<a id="-troubleshooting"></a>

## Troubleshooting

| Symptom | What to check |
|---|---|
| Unsupported device or kernel | Check the [device support guide](docs/S26-ULTRA-SUPPORT.md) and the release notes for your exact app build. Include the chipset and firmware in any report. |
| Failed attempt, freeze or reboot | Fully reboot before trying again. Keep the failed run log; repeated retries in one boot are not a recovery method. |
| Root works, but a module does not | Check the module's requirements and its manager logs. Successful root does not confirm that every module or injection framework has initialized. |
| Manager works, but this app's root actions fail | Grant this app superuser permission in the selected manager. |
| Root works, but SusFS is unavailable | Include the model, full kernel release and activation report. The shared bundle checks the kernel family; root-method support and live SusFS compatibility remain separate. |
| “Invalid auth token” from Shizuku | Delete the saved start token if unused, or replace it with the token supplied by your Shizuku build. |
| Root disappears after reboot | This is temporary root. Run the app again or configure Root on boot. For automatic restoration at the first PIN screen, follow the [before-unlock setup guide](docs/root-before-unlock.md). |

Use the [bug report form](https://github.com/xorpix/Root-My-Galaxy-Ultra/issues/new?template=bug_report.yml).
Include the full model number, chipset if known, firmware, app version and build
number. **History** contains individual runs and **Logs** contains general
diagnostics. Note the last successful stage and any freeze or reboot.

> [!TIP]
> Public issues and attachments are visible to everyone. Remove device
> identifiers, account details and tokens before sharing logs.

<a id="updates"></a>
<a id="-automatic-backend-updates"></a>

## Automatic backend updates

The [daily check](.github/WORKFLOWS.md) validates upstream changes without
publishing an APK. The [weekly workflow](tools/backend-refresh/README.md)
normally runs on Mondays at 03:17 UTC. If a backend or a reviewed patch
changes, it rebuilds the affected components and checks the APK before
publication. An unchanged week produces no release.

<a id="build"></a>
<a id="-build-from-source"></a>

## Build from source

[![Repository checks](https://github.com/xorpix/Root-My-Galaxy-Ultra/actions/workflows/repository-checks.yml/badge.svg?branch=main&event=push)](https://github.com/xorpix/Root-My-Galaxy-Ultra/actions/workflows/repository-checks.yml)

Use the repository root — the directory containing `gradlew.bat` and
`settings.gradle.kts`. Bundled backend binaries are already present; an ordinary
APK build does not require rebuilding the drivers.

**Requirements**

- JDK 21 or 25 to launch Gradle. The checked-in
  [daemon configuration](gradle/gradle-daemon-jvm.properties) selects **JDK 25**
  and provides download URLs; Java/Kotlin compilation targets **21**.
  Gradle can provision the daemon JDK if it is not installed
  ([Gradle documentation](https://docs.gradle.org/current/userguide/gradle_daemon.html#sec:daemon_jvm_criteria)).
- Android SDK Platform **37** (`platforms;android-37.0`), Build Tools **36.0.0**,
  NDK **28.2.13676358** and CMake **3.22.1**.
- The included Gradle wrapper. Internet access is needed for initial toolchain
  and dependency downloads.

### Windows / PowerShell

Clone the project if you do not already have a checkout:

```powershell
git clone https://github.com/xorpix/Root-My-Galaxy-Ultra.git
cd Root-My-Galaxy-Ultra
```

Create `local.properties` in that directory and set your actual SDK path.
Use forward slashes on Windows:

```properties
sdk.dir=C:/Users/YOUR_USER/AppData/Local/Android/Sdk
```

Then build:

```powershell
.\gradlew.bat :app:assembleDebug
```

### Linux / macOS

Set `sdk.dir` in `local.properties` to your SDK's absolute path, or set
`ANDROID_HOME`, then run:

```sh
sh ./gradlew :app:assembleDebug
```

The debug APK is written to `app/build/outputs/apk/debug/app-debug.apk`.
The build configuration is in [app/build.gradle.kts](app/build.gradle.kts).
Do not commit `local.properties` or signing secrets.

<details>
<summary><b>Release signing</b></summary>

Release builds require a signing key. Set `KEYSTORE_FILE`, `KEYSTORE_PASSWORD`,
`KEY_ALIAS` and `KEY_PASSWORD` in the environment, or create the ignored file
`keystore/keystore.properties`:

```properties
storeFile=keystore/release.p12
storeType=PKCS12
storePassword=YOUR_STORE_PASSWORD
keyAlias=YOUR_KEY_ALIAS
keyPassword=YOUR_KEY_PASSWORD
```

Build with `:app:assembleRelease` instead of `:app:assembleDebug`.
Debug builds use the configured release key when present, otherwise the local
Android debug key. Installing over an existing APK requires the same signing key.

</details>

<a id="&#xfe0f;-screenshots"></a>

## Screenshots

AZHL screenshots from an earlier build; labels may differ in current releases.

<div align="center">
<img width="240" alt="Home showing an active BakaSU backend" src="docs/screenshots/home.jpg" />
&nbsp;&nbsp;
<img width="240" alt="Settings showing bundled payloads" src="docs/screenshots/settings.jpg" />
</div>

<a id="credits"></a>
<a id="-credits-and-source-notes"></a>

## Credits and source notes

- [BuSung-dev / Root My Galaxy](https://github.com/BuSung-dev/Root-My-Galaxy)
  — original application.
- [rushiranpise / Root My Galaxy Next](https://github.com/rushiranpise/Root-My-Galaxy-Next)
  — upstream fork and application foundation.
- **M3Q Root / @bklyn_syed** — M3Q payload used for AZHL. The bundled payload is a
  prebuilt binary; the reference code under `native/azhl` is not a complete source
  reproduction of it. See [AZHL provenance](native/azhl/ORIGIN.md),
  [third-party notices](native/azhl/NOTICE) and
  [helper variant metadata](app/src/main/assets/m3q/helper-variants.json).
- [diabl0w / DFRoot](https://github.com/diabl0w/DFRoot) — DirtyFrag integration.
  See [DirtyFrag provenance and licensing notes](app/src/main/cpp/dirtyfrag/DF_ORIGIN.md).
- **woshigenm, gsmchen and jonrazta89** — CVE-2026-99491 research, Samsung port
  and 1Root-S26 integration. See [RMGU's port provenance](app/src/main/cpp/cve99491/ORIGIN.md).
- **SusFS contributors** — native module integration; [Samsung source and validation](docs/susfs-repairs-20261103/README.md) and [module licensing notices](app/src/main/assets/susfs/NOTICE.txt).
- **KernelSU, KernelSU-Next, BakaSU, KowSU and SukiSU Nova contributors** — root backends;
  [source revisions and Samsung patches](backends/README.md).

---

The application repository carries the [Apache 2.0 license](LICENSE).
Third-party components retain their own terms; consult the linked provenance and
notice files, including the separate licensing status documented for DirtyFrag.
