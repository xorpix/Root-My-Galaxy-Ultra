# Bundled backends

| Backend | Driver / UAPI | Source | Daemon |
|---|---|---|---|
| KernelSU | 32764 / 7 | [825a389b](https://github.com/tiann/KernelSU/commit/825a389b6880bfdd483ab80e2d5949d0456162e0) | 3.3.1-84-g825a389b |
| KernelSU-Next | 33762 / 7 | [24333d04](https://github.com/KernelSU-Next/KernelSU-Next/commit/24333d04015b1ff00cfca94da4d2273d35cb6490) | 3.4.2-407-g24333d04 |
| BakaSU | 35307 / 6 | [dca70aef](https://github.com/Baka-SU/BakaSU/commit/dca70aefe5dc9e3abc09f2998ac643ffc83fd60f) | 4.2.0-rc3-136-gdca70aef |
| KowSU | 32794 / 6 | [c4c9385f](https://github.com/KOWX712/KernelSU/commit/c4c9385f1dbd1dd344eed1c5970417be8a1fe8d7) | 3.3.0-193-gc4c9385f |
| SukiSU Nova | 35175 / 6 | [d481f4d0](https://git.zako.shirkneko.top:20004/shirkneko/SukiSU/commit/d481f4d0965a418fbe5bb7d9986306d6f5d3735a) | manager-ci |

Each folder contains the exact driver/daemon hashes and the complete Samsung
compatibility patch for that revision. Keep these records in git: they are used
by the weekly build and by `tools/test_backend_bundle.py`.

Use a manager matching the UAPI shown for its backend. BakaSU retains the internal `resukisu` id.
After installing a new APK, fully reboot and activate root to load its driver.
A manager APK update alone does not replace the running driver.

Build and bundle validation is not phone testing. Firmware support, exploit
algorithms, and Samsung compatibility behavior are not changed by this pipeline.
See [the build workflow](../tools/backend-refresh/README.md).
