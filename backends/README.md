# Bundled backends

| Backend | Driver / UAPI | Source | Daemon |
|---|---|---|---|
| KernelSU | 32778 / 7 | [28e7f5ed](https://github.com/tiann/KernelSU/commit/28e7f5edcb1cf5b8384b6b6fcb6f8ab9792591ca) | 3.3.2-11-g28e7f5ed |
| KernelSU-Next | 33769 / 7 | [020e3080](https://github.com/KernelSU-Next/KernelSU-Next/commit/020e3080723f0bbff49f823f577608240a615888) | 3.4.2-414-g020e3080 |
| BakaSU | 35353 / 7 | [591cb528](https://github.com/Baka-SU/BakaSU/commit/591cb52819a0c2fb5f4e3d1cf239eba5a201a842) | 1.0.0-12-g591cb528 |
| KowSU | 32805 / 7 | [caea0e21](https://github.com/KOWX712/KernelSU/commit/caea0e21dea99cd090800b3bb950df52f59f5aa0) | 3.3.2-38-gcaea0e21 |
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
