# SukiSU Nova backend

SukiSU Nova is a fifth independent backend, using `SukiSU-Nova/SukiSU-Nova`
on `main`. The pin is `1439545f12bffe0263690ba862139b70ee5f20cf`: driver
35004, UAPI 6, daemon `manager-ci-7-g1439545f`. The driver version is
`30000 + commit count + 996`, which is Nova's own Kbuild formula. Its
manager package is `com.sukisu.nova`. KernelSU's manager is not Nova's
manager.

The driver and daemon are built together with RMGU's pinned Android 16 / 6.12
DDK and Rust 1.98.1. The Samsung compatibility changes are adapted from RMGU's
KernelSU patch onto Nova's current tree: the RKP kprobe sucompat path,
including the faccessat/fchownat timing balance, plus the KDP and DEFEX
pieces. Nova's UAPI headers and version formula stay unchanged.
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

Weekly builds and daily compatibility checks include Nova's `main` branch.
The manager downloader uses `manager.yml` and the `manager-gradle` artifact.
A verified manager link is filled in when an official build matches UAPI 6.
Until then the README points at the official workflow instead of a download
that could not be checked.

The bundled SusFS implementation is unchanged. These checks do not establish
on-device compatibility. From a full reboot, select SukiSU Nova, activate
root, verify it in Nova's own manager, and check root, modules, SusFS and
recovery before treating it as hardware-validated.
