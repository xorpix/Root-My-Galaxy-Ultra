# SukiSU Nova backend

SukiSU Nova is a fifth independent backend. The GitHub repository
`SukiSU-Nova/SukiSU-Nova` stopped on 17 November 2026 at
`1439545f12bffe0263690ba862139b70ee5f20cf`. Development continues on
[shirkneko/SukiSU](https://git.zako.shirkneko.top:20004/shirkneko/SukiSU)
`main`. That commit is an ancestor of the current tip: the tip used for the
next matched build is 153 commits later. The driver version remains
`30000 + commit count + 996`. The manager package is `com.sukisu.nova`.
KernelSU's manager is not Nova's manager. Current manager APKs are published
to the [Codeberg release mirror](https://codeberg.org/zako_nya/SukiSU/releases/tag/manager-ci),
not GitHub Actions.

The 1.4.15 pair is still the one in this tree until the weekly build replaces
it: driver 35004, UAPI 6, daemon `manager-ci-7-g1439545f`. The driver and
daemon are built together with RMGU's pinned Android 16 / 6.12 DDK and Rust
1.98.1. The Samsung compatibility changes are the RKP kprobe sucompat path,
including the faccessat/fchownat timing balance, plus the KDP and DEFEX
pieces. They were rebased onto the current tip; the driver version is taken
from `git rev-list --count HEAD` so a detached build matches the daemon.
Nova's UAPI headers stay unchanged.
`backends/sukisu/build-manifest.json` records the exact built source,
compatibility patch and output hashes. The bundled daemon is
`app/src/main/assets/azhl/sukisu/ksud` (6382096 bytes,
`790001a7e50713f07aac2356210d3ac1bdfad4c727ac15bfab44dd01ba09ec5d`); the same
bytes are the JNI copy `libm3qksud_sukisu.so`. The embedded driver is
619016 bytes,
`0587ed51864dba8f1e6ee6ae6301a9bbdce44c3b67bf1948b27f8afbe462a01a`.

The app includes Nova in the backend selector, manager identification,
AZHL/M3Q bundle and both recorded DirtyFrag profiles. Selection still
requires a full reboot when another backend is already loaded.

M3Q uses a generated helper with driver version 35004 and UAPI 6. Its fork
path omits the standard KernelSU manager override. DirtyFrag uses
`dirtyfrag-android16-6.12-sukisu.ko`, derived from the verified KernelSU
bridge by blanking that same override in non-executable data. The staged
daemon then keeps its compiled `com.sukisu.nova` default. `exp.c` selects
this bridge for `sukisu`. The edit is recorded in
`backends/sukisu/dirtyfrag-bridge.json`.

Weekly builds and daily compatibility checks clone Nova's git host, not the
frozen GitHub repository. The manager downloader does not treat a GitHub
Actions artifact as Nova's manager. The app opens the Codeberg release, which
is where the official APKs are. A verified per-commit manager link is filled
in only when that release can be checked against the bundled UAPI.

The bundled SusFS implementation is unchanged. These checks do not establish
on-device compatibility. From a full reboot, select SukiSU Nova, activate
root, verify it in Nova's own manager, and check root, modules, SusFS and
recovery before treating it as hardware-validated.
