# Bundled backends

| Backend | Driver / UAPI | Source | Daemon |
|---|---|---|---|
| KernelSU | 32762 / 6 | [d83cdacd](https://github.com/tiann/KernelSU/commit/d83cdacdd203b3aaf4d0930ffa689b1ca53ceb3f) | 3.3.1-82-gd83cdacd |
| KernelSU-Next | 33760 / 6 | [b810f4c6](https://github.com/KernelSU-Next/KernelSU-Next/commit/b810f4c6e78bbde8fba7a5f5d2d9c609634092ab) | 3.4.2-405-gb810f4c6 |
| BakaSU | 35307 / 6 | [dca70aef](https://github.com/Baka-SU/BakaSU/commit/dca70aefe5dc9e3abc09f2998ac643ffc83fd60f) | 4.2.0-rc3-136-gdca70aef |
| KowSU | 32783 / 6 | [cc15fe01](https://github.com/KOWX712/KernelSU/commit/cc15fe01543d6aedca1b381ed4e0f0fd07941bba) | 3.3.0-182-gcc15fe01 |
| SukiSU Nova | 35004 / 6 | [1439545f](https://github.com/SukiSU-Nova/SukiSU-Nova/commit/1439545f12bffe0263690ba862139b70ee5f20cf) | manager-ci-7-g1439545f |

Each folder contains the exact driver/daemon hashes and the complete Samsung
compatibility patch for that revision. Keep these records in git: they are used
by the weekly build and by `tools/test_backend_bundle.py`.

Use a manager matching the UAPI shown for its backend. BakaSU retains the internal `resukisu` id.
After installing a new APK, fully reboot and activate root to load its driver.
A manager APK update alone does not replace the running driver.

Build and bundle validation is not phone testing. Firmware support, exploit
algorithms, and Samsung compatibility behavior are not changed by this pipeline.
See [the build workflow](../tools/backend-refresh/README.md).
