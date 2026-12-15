# Bundled backends

| Backend | Driver / UAPI | Source | Daemon |
|---|---|---|---|
| KernelSU | 32773 / 7 | [861089b5](https://github.com/tiann/KernelSU/commit/861089b5a268567ea4fe5a611d2e258361e8d84e) | 3.3.2-6-g861089b5 |
| KernelSU-Next | 33765 / 7 | [9dce8be9](https://github.com/KernelSU-Next/KernelSU-Next/commit/9dce8be9f3e43d2fc4120fc5e952b91202f106df) | 3.4.2-410-g9dce8be9 |
| BakaSU | 35308 / 6 | [ee6f4c6d](https://github.com/Baka-SU/BakaSU/commit/ee6f4c6d95aceb355856382e933b796e32df47d1) | 4.2.0-rc3-137-gee6f4c6d |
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
