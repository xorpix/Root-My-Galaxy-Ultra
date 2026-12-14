# Weekly backend builds and releases

[Weekly backend release](../../.github/workflows/backend-refresh.yml) checks the
five official source branches every **Monday at 03:17 UTC**:

| Backend | Official source branch | Internal id |
|---|---|---|
| KernelSU | `tiann/KernelSU`, `main` | `kernelsu` |
| KernelSU-Next | `KernelSU-Next/KernelSU-Next`, `dev` | `kernelsu-next` |
| BakaSU | `Baka-SU/BakaSU`, `main` | `resukisu` |
| KowSU | `KOWX712/KernelSU`, `master` | `kowsu` |
| SukiSU Nova | `shirkneko/SukiSU` on its own git host, `main` | `sukisu` |

A manual replacement release can skip one scheduled run. The workflow's
`schedule_gate` records that UTC date with `--skip-date`. The recorded exception
is 2026-12-08, which has passed, so Monday 14 December 2026 runs the normal
check. The gate only affects the selected scheduled run.
Manual runs and pull-request validation continue to run, and later Mondays
resume the normal schedule.

When there are new commits or reviewed Samsung patch updates, it snapshots those revisions, builds each changed
kernel driver and daemon as a matched pair, updates the bundled files and helper
version/hash records, runs the bundle checks and Android unit tests, and builds
the release APK. Unchanged backends retain their verified binaries. An unchanged
week uses no native build, creates no commit, and publishes no release.
Updating a compatibility patch rebuilds its driver/daemon pair even when the
upstream revision and native version stay the same.

Each updated backend build also refreshes the README's manager download links.
KernelSU, KernelSU-Next, BakaSU and KowSU are taken from the official manager
workflow on the configured source branch. SukiSU Nova is taken from its Codeberg
release: the arm64 APK only, with its size checked against that release, its
build number checked against the bundled driver, and its UAPI read from the
ARM64 library that exports `com.sukisu.nova`'s JNI getter. That library's file
name is not stable. The GitHub refresh downloads a release artifact, checks its
SHA-256 against GitHub's artifact record, checks the manager build number, and
reads the ARM64 library's UAPI getter without executing the APK. BakaSU selects
the ARM64 release APK rather than a debug or spoofed manager.

If the exact manager build is not ready or has been removed, it checks the latest
successful official manager builds on that source branch for a compatible UAPI.
If none pass, it rechecks and retains a previous verified manager with the same UAPI and
reports a warning. A temporary API/download outage
also preserves the previous link. A known expired or incompatible previous
artifact is replaced with an official-builds link instead of a broken download.
Manager availability does not block a valid backend APK release. The workflow
summary and the build artifact's `validation/manager-downloads.json` record the
chosen upstream runs, APK/artifact hashes, UAPI versions and expiry dates.
Unchanged weeks continue to skip the build and publication.

[Daily backend compatibility](../../.github/workflows/backend-compatibility.yml)
checks at **02:43 UTC every day**, before Monday's weekly run. It validates the current bundle, snapshots
the same upstream branches, and checks changed sources against the same
UAPI/version and Samsung patch rules used by the weekly build. It does not
download toolchains, execute upstream build scripts, sign an APK or publish.
A default-branch failure opens one bot-owned issue with a link to the run and
logs. Further failures update that issue; a successful check closes it. The
notification job needs `issues: write`, but the check job has read-only access.
Backend-related changes merged into `main` also run this check, so a repaired
refresh can resolve its alert immediately instead of waiting for the next day.
GitHub scheduling delays still apply; this is early warning, not a guarantee
that an upstream update cannot arrive immediately before the weekly build.

A fresh job checks the resulting source patch and APK contents, signs the APK
with your existing release key, and verifies its certificate. It then commits
the source update to the default branch and creates the release tag and GitHub
release. An untagged app version is pending and is kept: a refresh on `1.2.24`
joins that release and renders its curated notes. Once a numeric tag exists,
the next unused patch version is selected. CI prerelease tags do not consume
the pending version. Existing tags are never moved or overwritten. The branch
and tag are pushed together without force; if
the branch advanced during the build, the run stops so your changes are retained.

The release includes `RootMyGalaxyUltra-VERSION.apk`, `SHA256SUMS`, release notes
with the upstream revisions, and `apply-matched-backends.patch`. GitHub once
accepted some of `gh release create`'s assets and silently dropped one, so each
asset is now uploaded as its own checked call to the hidden draft and verified
by name and byte size before the release is revealed. The tag points
to the actual updated source, including its bundled binaries and provenance.
These are regular releases. Build results do not claim hardware validation.

## One-time setup

Merge the workflow into the default branch. GitHub only runs scheduled workflows
from that branch. In **Settings → Secrets and variables → Actions**, configure
these repository secrets (the existing release workflow uses these same names):

| Secret | Value |
|---|---|
| `KEYSTORE_BASE64` | Base64 of the existing release keystore file |
| `KEYSTORE_PASSWORD` | Keystore password |
| `KEY_ALIAS` | Alias for the existing release signing key |
| `KEY_PASSWORD` | Signing key password |

Use the key that signed your previous releases so users can upgrade without
uninstalling. Do not generate a replacement key for this workflow or commit it.
The build job uses a disposable key; the real key is used only in the fresh
signing job. It is not available to upstream kernel/Cargo build commands.

PowerShell, to copy the keystore's base64 to the clipboard for the secret editor:

```powershell
[Convert]::ToBase64String([IO.File]::ReadAllBytes("C:\path\release.p12")) | Set-Clipboard
```

Actions must be enabled and allowed to push the default branch and release tags.
The publishing job requests `contents: write`. If branch/tag rules require a PR,
the workflow stops at the push; it does not bypass those rules. No personal
access token or automatic approval of pull requests is required.

Open **Actions → Weekly backend release → Run workflow**, select the default
branch, and leave `publish` checked for a manual run. Uncheck `publish` to build
an update artifact without the signing secrets, git push, or release. That
artifact's `apk-input.apk` has a disposable signature and is not the release APK.
Build-only mode also accepts a non-default branch, so you can test the workflow
on a pull request branch before merging it. Publishing requires the default branch.
Choose **force_rebuild** to rebuild all four pairs even when an upstream source
pin is unchanged. Backend-kit pull requests build the changed pairs without publishing.
Repository pull requests that change the backend kit automatically run the
compatibility check and the build-only weekly workflow. Changed backends are
compiled and the Android tests/APK build run with a disposable key. These PR
runs do not create compatibility alert issues or publish releases.
GitHub may delay scheduled runs; public-repository schedules can be disabled
after 60 days without repository activity.

## Files to retain

Keep `tools/backend-refresh/`, `tools/build_backend.py`, the provisioner scripts,
the workflow, and **`backends/`** in git. `backends/*/build-manifest.json` and its
referenced patch identify the binaries currently bundled in the app. They are
build inputs, not disposable validation output. The three old `*-previous.json`
files were replaced by these current records; the old fixed `app_base` guard is
no longer used as a recurring baseline. Each run instead binds to its checked-out
source commit and verifies its current records and asset/helper hashes.

The restored 32661/33319/35212 records came from successful Actions run
[37351291263](https://github.com/xorpix/Root-My-Galaxy-Ultra/actions/runs/37351291263).
Their daemon/helper hashes match the binaries committed in version 1.1.5.
Download wrapper patches, old `changed-sources/`, and downloaded validation
folders can be removed after application. Do not remove the retained kit or
its checksum-pinned compatibility patches.

## What stops an automatic release

An upstream history rewrite stops both the daily check and weekly build until
the exact old/new revision pair has been reviewed. On 2026-10-21, Next replaced
the history containing `d65c9db1` with `b427a3f9`. Their UAPI and version
formulas are unchanged, the driver version increases from 33403 to 33405, and
the Samsung compatibility patch applies directly. `refresh.py` records only
that exact backend/revision transition; other rewrites still require review.
The bundled targets remain pinned to their existing built binaries until the
normal matched driver/daemon build, validation and staging steps finish.

KoW's 2026-10-30 rebase from `6366f25b` to `6ecdd692` is recorded as a reviewed
replacement anchor. Its UAPI and version formulas are unchanged, the version
increases from 32737 to 32740, and the Samsung patch applies directly. That exact
backend/old-pin pair can advance to the anchor or a Git-proven descendant of it;
this allows normal updates arriving before the next build. A different old pin,
another backend, missing anchor or another unrelated rewrite still stops. The
old pin must remain retrievable, and all UAPI/version, patch and native-build
checks still run. See [the source review](../../docs/archive/kowsu-history-review-20261031.md).

KowSU's 2026-11-21 rebase from `d4873310` to `44758e19` has also been
reviewed. The endpoint runtime changes select the first exact symbol match
and let logd read root-process attributes. UAPI and userspace sources are
identical, the version increases from 32761 to 32766, and the existing Samsung
patch applies directly. The exception is limited to the recorded old pin and
replacement anchor or its proven descendants. See
[the maintenance review](../../docs/susfs-maintenance-20261122/README.md).

The existing Samsung compatibility patch must apply to the selected upstream
revision directly or through a conflict-free Git three-way merge using the
original source blobs. Samsung initialization variables are scoped inside the
Samsung setup blocks, so upstream edits to the startup banner do not invalidate
those changes. Three-way checks use a private Git index; missing base blobs and
conflicts stop before source is changed. There is no whitespace/fuzz relaxation
or automatic conflict resolution. The complete merged source patch is retained
as build provenance and becomes the next build's reviewed template. The UAPI
recorded for each backend, upstream version calculation, complete source history,
and the helper's existing version encoding must remain compatible. Driver version
edits are scoped to backend identities because forks can share version numbers. KernelSU UAPI 6
was reviewed with its unchanged four-field GET_INFO layout and ioctl; the new
symbol lookup command and preinit flag are additive. KernelSU 7 and KernelSU-Next 7,
reviewed on 2026-12-11, add UID-policy snapshot and event-fd ioctls 24 and 25.
GET_INFO, its ioctl, the install-fd magic and the existing flag bits are unchanged,
and Next's downstream ioctls 98 and 99 stay. The helper's UAPI immediate still fits.
BakaSU UAPI 6 was reviewed
the same way on 2026-10-24 for 1.2.24: its additions mirror the KernelSU 6
symbol lookup command and preinit flag, every pre-existing downstream ioctl
number and the GET_INFO layout stay as-is, and the get_feature supported byte
became zero-compatible flag bits. KernelSU-Next follows the same reviewed UAPI 7.
KowSU and SukiSU Nova, reviewed on 2026-12-13, use that same UAPI 7. Their
GET_INFO layout, ioctl 2, install-fd magic and existing flag bits are unchanged;
ioctls 24 and 25 are the UID-policy snapshot and event fd. KowSU's Samsung patch
still applies directly on `05fa1d8f` after the 2026-12-14 rewrite. That rewrite
leaves the kernel and UAPI 7 unchanged; ksud's boot KMI parser adds an
android17-6.18 generation suffix and does not change android16-6.12. SukiSU Nova's version remains
`30000 + commit count + 996`, and its manager package is `com.sukisu.nova`.
See [its integration record](../../docs/sukisu-backend.md).
The generator patches each helper's expected UAPI and success
message together, and the app requires that exact backend/API pair. Upstream UAPI
headers remain unmodified. A new API number, control layout or GET_INFO ioctl
requires further review before automation accepts it.

All changed native builds must succeed before any app bundle is staged. The
exact built driver must be recoverable from its daemon. Catalogs, JNI copies,
helper hashes and runtime versions must agree; tests and the APK build must pass.
Recurring refreshes preserve firmware/routing, exploit files and bridge binaries.
KowSU was added with its own bridge in a separate reviewed integration; see
[its integration record](../../docs/kowsu-backend.md). This does
not add firmware/device support, port an exploit, add SUSFS, or retune root attempts.

Failed build logs and test reports are uploaded to the workflow run. If signing
or publication fails, the source patch and any verified signed APK are preserved
as an unpublished artifact. Nothing becomes a published release before the APK
and signature checks pass. If the branch/tag push succeeds but GitHub release
publication then fails, finish the draft release or run the existing **Release
Build** workflow at that version; do not move the tag or force-reset the branch.
A bot push intentionally does not trigger the separate CI/back-merge workflows.
Dispatch **Back-merge** separately if you want to bring this update into `dev`.

After installing an updated APK, fully reboot and activate root to load its
bundled driver. Updating a manager APK alone does not replace the running driver.

## Local inspection

From a clean, committed checkout:

```sh
python3 tools/test_m3q_host.py BundleTests
python3 tools/test_backend_bundle.py
python3 tools/backend-refresh/test_refresh.py
python3 tools/backend-refresh/test_patching.py
python3 tools/backend-refresh/test_notify.py
python3 tools/backend-refresh/test_managers.py
python3 tools/backend-refresh/probe.py --output /tmp/upstream-heads.json
python3 tools/backend-refresh/refresh.py --work /tmp/rmgu-build --snapshot /tmp/upstream-heads.json --discover-only
```

`--discover-only` clones changed sources and checks the UAPI/version rules and
patch application without provisioning compilers or building. Use a fresh work
directory for each run. Omit that flag to build the matched update on a Linux
machine with the pinned DDK/NDK prerequisites; add `--release` to prepare a patch
version bump and release metadata. The workflow provisions these dependencies.
