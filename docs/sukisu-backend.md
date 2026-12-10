# SukiSU Nova backend

SukiSU Nova is a fifth independent backend. The GitHub repository
`SukiSU-Nova/SukiSU-Nova` stopped on 17 November 2026 at
`1439545f12bffe0263690ba862139b70ee5f20cf`. Development continues on
[shirkneko/SukiSU](https://git.zako.shirkneko.top:20004/shirkneko/SukiSU)
`main`. The 1.4.16 pin is `e85c7863c22bdbb3f55b31995706c1c328f53e23`: driver
35157, UAPI 6, daemon `manager-ci`. That is 153 commits after the 1.4.15 pin.
The driver version remains `30000 + commit count + 996`. The manager package
is `com.sukisu.nova`. KernelSU's manager is not Nova's manager.

The manager APK is the arm64 build from the
[Codeberg release](https://codeberg.org/zako_nya/SukiSU/releases/tag/manager-ci),
not a GitHub Actions artifact. The native library file name inside that APK is
not stable. The weekly refresh checks the release's declared size, the build
number in the file name, and the UAPI getter exported as
`com.sukisu.nova`'s JNI symbol.

The driver and daemon are built together with RMGU's pinned Android 16 / 6.12
DDK and Rust 1.98.1. The Samsung compatibility changes are the RKP kprobe
sucompat path, including the faccessat/fchownat timing balance, plus the KDP
and DEFEX pieces. The driver version is taken from `git rev-list --count HEAD`
so a detached build matches the daemon. Nova's UAPI headers stay unchanged.
`backends/sukisu/build-manifest.json` records the exact built source,
compatibility patch and output hashes. The bundled daemon is
`app/src/main/assets/azhl/sukisu/ksud` (6628808 bytes,
`c919ae8789b1e9e56ca9d906f8e558642af5eeb560cf90399dba2d16338599e8`); the same
bytes are the JNI copy `libm3qksud_sukisu.so`. The embedded driver is
620088 bytes,
`55366ef036d6ce86f2bcb8b9c86f9b982e982a725a7e4d373166906bfd3a4b61`.

The app includes Nova in the backend selector, manager identification,
AZHL/M3Q bundle and both recorded DirtyFrag profiles. Selection still
requires a full reboot when another backend is already loaded.

M3Q uses a generated helper with driver version 35157 and UAPI 6. Its fork
path omits the standard KernelSU manager override. DirtyFrag uses
`dirtyfrag-android16-6.12-sukisu.ko`, derived from the verified KernelSU
bridge by blanking that same override in non-executable data. The staged
daemon then keeps its compiled `com.sukisu.nova` default. `exp.c` selects
this bridge for `sukisu`. The edit is recorded in
`backends/sukisu/dirtyfrag-bridge.json`.

Weekly builds and daily compatibility checks clone Nova's git host, not the
frozen GitHub repository. A refused connection is retried. The manager
downloader does not treat a GitHub Actions artifact as Nova's manager. The
default install resolves the Codeberg release and opens the arm64 APK, and
falls back to the release page if that read fails.

The bundled SusFS implementation is unchanged. These checks do not establish
on-device compatibility. From a full reboot, select SukiSU Nova, activate
root, verify it in Nova's own manager, and check root, modules, SusFS and
recovery before treating it as hardware-validated.