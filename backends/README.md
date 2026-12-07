# Bundled backends

| Backend | Driver / UAPI | Source | Daemon |
|---|---|---|---|
| KernelSU | 32751 / 6 | [8153c346](https://github.com/tiann/KernelSU/commit/8153c3466c35f899f26f2b7f2551cb1255c08784) | 3.3.1-71-g8153c346 |
| KernelSU-Next | 33760 / 6 | [b810f4c6](https://github.com/KernelSU-Next/KernelSU-Next/commit/b810f4c6e78bbde8fba7a5f5d2d9c609634092ab) | 3.4.2-405-gb810f4c6 |
| BakaSU | 35306 / 6 | [ed3c9830](https://github.com/Baka-SU/BakaSU/commit/ed3c98302882e9e47b03e71586962d9dd4d151ec) | 4.2.0-rc3-135-ged3c9830 |
| KowSU | 32777 / 6 | [17e851f1](https://github.com/KOWX712/KernelSU/commit/17e851f110297141fba4813b47ee5f129d5c199f) | 3.3.0-176-g17e851f1 |

Each folder contains the exact driver/daemon hashes and the complete Samsung
compatibility patch for that revision. Keep these records in git: they are used
by the weekly build and by `tools/test_backend_bundle.py`.

Use a manager matching the UAPI shown for its backend. BakaSU retains the internal `resukisu` id.
After installing a new APK, fully reboot and activate root to load its driver.
A manager APK update alone does not replace the running driver.

Build and bundle validation is not phone testing. Firmware support, exploit
algorithms, and Samsung compatibility behavior are not changed by this pipeline.
See [the build workflow](../tools/backend-refresh/README.md).
