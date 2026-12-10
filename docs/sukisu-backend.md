# SukiSU Nova backend

SukiSU Nova is a fifth independent backend, using `SukiSU-Nova/SukiSU-Nova`
on `main`. The pin is `1439545f12bffe0263690ba862139b70ee5f20cf`: driver
35004, UAPI 6, daemon `manager-ci-7-g1439545f`. The driver version is
`30000 + commit count + 996`, which is Nova's own Kbuild formula. Its
manager package is `com.sukisu.nova`. KernelSU's manager is not Nova's
manager.

The Samsung compatibility changes are adapted from RMGU's KernelSU patch
onto Nova's current tree: the RKP kprobe sucompat path, including the
faccessat/fchownat timing balance, plus the KDP and DEFEX pieces. Nova's
UAPI headers and version formula stay unchanged. The first matched driver
and daemon are produced by the weekly native build. Until that pair is
committed, the catalog entry stays empty and this backend cannot be loaded.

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

The bundled SusFS implementation is unchanged. These checks do not establish
on-device compatibility. From a full reboot, select SukiSU Nova, activate
root, verify it in Nova's own manager, and check root, modules, SusFS and
recovery before treating it as hardware-validated.
