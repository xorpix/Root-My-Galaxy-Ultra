# Bundled backends

| Backend | Driver / UAPI | Source | Daemon |
|---|---|---|---|
| KernelSU | 32746 / 6 | [2662265f](https://github.com/tiann/KernelSU/commit/2662265f6cae337e420a189d672e35ce9688e832) | 3.3.1-66-g2662265f |
| KernelSU-Next | 33756 / 6 | [c0f28980](https://github.com/KernelSU-Next/KernelSU-Next/commit/c0f28980a3179a3b87f444c64058de733d8af705) | 3.4.2-401-gc0f28980 |
| BakaSU | 35294 / 6 | [8f80c067](https://github.com/Baka-SU/BakaSU/commit/8f80c0678b562177ebd96ac7a5b5310e6a21cb72) | 4.2.0-rc3-123-g8f80c067 |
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
