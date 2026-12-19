# Bundled backends

| Backend | Driver / UAPI | Source | Daemon |
|---|---|---|---|
| KernelSU | 32775 / 7 | [aa2bf79f](https://github.com/tiann/KernelSU/commit/aa2bf79f14b2ccb416f6e9cf5cc7ff3d76210e15) | 3.3.2-8-gaa2bf79f |
| KernelSU-Next | 33767 / 7 | [637c18ba](https://github.com/KernelSU-Next/KernelSU-Next/commit/637c18ba359ea6e63bb7d32e1876853513dc447c) | 3.4.2-412-g637c18ba |
| BakaSU | 35345 / 7 | [3048ad8f](https://github.com/Baka-SU/BakaSU/commit/3048ad8f707e6b72bb9f49da910a1a8e703f085a) | 1.0.0-4-g3048ad8f |
| KowSU | 32800 / 7 | [05fa1d8f](https://github.com/KOWX712/KernelSU/commit/05fa1d8f58f9f31146c317c2e3ecd92eddf8101e) | 3.3.2-33-g05fa1d8f |
| SukiSU Nova | 35198 / 7 | [4d2be920](https://git.nya.shirkneko.top:20003/shirkneko/SukiSU/commit/4d2be92086794b33afad813e7e032dab99a97623) | manager-ci-2-g4d2be920 |

Each folder contains the exact driver/daemon hashes and the complete Samsung
compatibility patch for that revision. Keep these records in git: they are used
by the weekly build and by `tools/test_backend_bundle.py`.

Use a manager matching the UAPI shown for its backend. BakaSU retains the internal `resukisu` id.
After installing a new APK, fully reboot and activate root to load its driver.
A manager APK update alone does not replace the running driver.

Build and bundle validation is not phone testing. Firmware support, exploit
algorithms, and Samsung compatibility behavior are not changed by this pipeline.
See [the build workflow](../tools/backend-refresh/README.md).
