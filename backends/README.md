# Bundled backends

| Backend | Driver / UAPI | Source | Daemon |
|---|---|---|---|
| KernelSU | 32776 / 7 | [dc48a9d7](https://github.com/tiann/KernelSU/commit/dc48a9d7b929957d5d0204390aaa1d4f6e37f8e6) | 3.3.2-9-gdc48a9d7 |
| KernelSU-Next | 33767 / 7 | [637c18ba](https://github.com/KernelSU-Next/KernelSU-Next/commit/637c18ba359ea6e63bb7d32e1876853513dc447c) | 3.4.2-412-g637c18ba |
| BakaSU | 35348 / 7 | [fa2d5e6d](https://github.com/Baka-SU/BakaSU/commit/fa2d5e6d9b12ad1afea5e3c36463aca3ef6b42cd) | 1.0.0-7-gfa2d5e6d |
| KowSU | 32803 / 7 | [df4de3f2](https://github.com/KOWX712/KernelSU/commit/df4de3f2aaabdcbf87397c1e494996820ef22328) | 3.3.2-36-gdf4de3f2 |
| SukiSU Nova | 35204 / 7 | [0635e35c](https://git.nya.shirkneko.top:20003/shirkneko/SukiSU/commit/0635e35c6e6348f3be3502b1cadc56dfa9684ba5) | 3.0.1-1-g0635e35c |

Each folder contains the exact driver/daemon hashes and the complete Samsung
compatibility patch for that revision. Keep these records in git: they are used
by the weekly build and by `tools/test_backend_bundle.py`.

Use a manager matching the UAPI shown for its backend. BakaSU retains the internal `resukisu` id.
After installing a new APK, fully reboot and activate root to load its driver.
A manager APK update alone does not replace the running driver.

Build and bundle validation is not phone testing. Firmware support, exploit
algorithms, and Samsung compatibility behavior are not changed by this pipeline.
See [the build workflow](../tools/backend-refresh/README.md).
