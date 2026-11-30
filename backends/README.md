# Bundled backends

| Backend | Driver / UAPI | Source | Daemon |
|---|---|---|---|
| KernelSU | 32743 / 6 | [b318656a](https://github.com/tiann/KernelSU/commit/b318656a8f1b7b8e7b3640054b03fa9ab4461a42) | 3.3.1-63-gb318656a |
| KernelSU-Next | 33749 / 6 | [51b64237](https://github.com/KernelSU-Next/KernelSU-Next/commit/51b64237876f75905a448c64fdf7ee9079e08bf1) | 3.4.2-394-g51b64237 |
| BakaSU | 35292 / 6 | [6a9851e0](https://github.com/Baka-SU/BakaSU/commit/6a9851e06ef5173af3f9b4c22231817bec5bb828) | 4.2.0-rc3-121-g6a9851e0 |
| KowSU | 32771 / 6 | [9c3618db](https://github.com/KOWX712/KernelSU/commit/9c3618dbf10ffb533b9d6dc6b3f1daf8bce1141a) | 3.3.0-170-g9c3618db |

Each folder contains the exact driver/daemon hashes and the complete Samsung
compatibility patch for that revision. Keep these records in git: they are used
by the weekly build and by `tools/test_backend_bundle.py`.

Use a manager matching the UAPI shown for its backend. BakaSU retains the internal `resukisu` id.
After installing a new APK, fully reboot and activate root to load its driver.
A manager APK update alone does not replace the running driver.

Build and bundle validation is not phone testing. Firmware support, exploit
algorithms, and Samsung compatibility behavior are not changed by this pipeline.
See [the build workflow](../tools/backend-refresh/README.md).
