# Bundled backends

| Backend | Driver / UAPI | Source | Daemon |
|---|---|---|---|
| KernelSU | 32774 / 7 | [6f02d301](https://github.com/tiann/KernelSU/commit/6f02d30148555d8bed2ac4a2da8e8063013bfa59) | 3.3.2-7-g6f02d301 |
| KernelSU-Next | 33766 / 7 | [27f6c02a](https://github.com/KernelSU-Next/KernelSU-Next/commit/27f6c02a92446178d48e685abb76899e4be0562d) | 3.4.2-411-g27f6c02a |
| BakaSU | 35309 / 6 | [963810b7](https://github.com/Baka-SU/BakaSU/commit/963810b7a14406599ced98b8d64107921b01a951) | 4.2.0-rc3-138-g963810b7 |
| KowSU | 32800 / 7 | [05fa1d8f](https://github.com/KOWX712/KernelSU/commit/05fa1d8f58f9f31146c317c2e3ecd92eddf8101e) | 3.3.2-33-g05fa1d8f |
| SukiSU Nova | 35192 / 7 | [4af42700](https://git.zako.shirkneko.top:20004/shirkneko/SukiSU/commit/4af427006d570ab563d886fbe842a8ddeb1e890d) | manager-ci |

Each folder contains the exact driver/daemon hashes and the complete Samsung
compatibility patch for that revision. Keep these records in git: they are used
by the weekly build and by `tools/test_backend_bundle.py`.

Use a manager matching the UAPI shown for its backend. BakaSU retains the internal `resukisu` id.
After installing a new APK, fully reboot and activate root to load its driver.
A manager APK update alone does not replace the running driver.

Build and bundle validation is not phone testing. Firmware support, exploit
algorithms, and Samsung compatibility behavior are not changed by this pipeline.
See [the build workflow](../tools/backend-refresh/README.md).
