# Bundled backends

| Backend | Driver / UAPI | Source | Daemon |
|---|---|---|---|
| KernelSU | 32769 / 7 | [bc3c423f](https://github.com/tiann/KernelSU/commit/bc3c423f98791c7c8e0932a9a7f2dd084351fd4d) | 3.3.2-2-gbc3c423f |
| KernelSU-Next | 33763 / 7 | [233dc619](https://github.com/KernelSU-Next/KernelSU-Next/commit/233dc619bd3af48e7007864228655d8cbe3f6458) | 3.4.2-408-g233dc619 |
| BakaSU | 35308 / 6 | [ee6f4c6d](https://github.com/Baka-SU/BakaSU/commit/ee6f4c6d95aceb355856382e933b796e32df47d1) | 4.2.0-rc3-137-gee6f4c6d |
| KowSU | 32797 / 7 | [4098c390](https://github.com/KOWX712/KernelSU/commit/4098c39088c9ca3720db97af2611ccc3d6a8800c) | 3.3.2-30-g4098c390 |
| SukiSU Nova | 35189 / 7 | [2fdbb653](https://git.zako.shirkneko.top:20004/shirkneko/SukiSU/commit/2fdbb653c467b3335d3a3d17c279a4fd750ff5d9) | manager-ci |

Each folder contains the exact driver/daemon hashes and the complete Samsung
compatibility patch for that revision. Keep these records in git: they are used
by the weekly build and by `tools/test_backend_bundle.py`.

Use a manager matching the UAPI shown for its backend. BakaSU retains the internal `resukisu` id.
After installing a new APK, fully reboot and activate root to load its driver.
A manager APK update alone does not replace the running driver.

Build and bundle validation is not phone testing. Firmware support, exploit
algorithms, and Samsung compatibility behavior are not changed by this pipeline.
See [the build workflow](../tools/backend-refresh/README.md).
