package dev.busung.s25uroot

internal enum class EarlyRootDeviceSupport { Checking, Supported, Unsupported, Unavailable }

/** One decision supplies both the switch state and the next setup step shown to the user. */
internal enum class EarlyRootAvailability {
    Checking, NeedsBootRoot, NeedsKernelLoading, DeviceUnavailable, Unsupported,
    NeedsHelper, UntrustedHelper, NeedsHelperUpdate, NeedsReboot, NeedsActivation,
    HelperUnavailable, Ready;

    fun canChange(enabled: Boolean, running: Boolean): Boolean = !running && (enabled || this == Ready)

    companion object {
        fun current(
            rootOnBoot: Boolean,
            loadKernelSu: Boolean,
            device: EarlyRootDeviceSupport,
            helper: D2Status?,
            helperReadFailed: Boolean = false,
        ): EarlyRootAvailability = when {
            !rootOnBoot -> NeedsBootRoot
            !loadKernelSu -> NeedsKernelLoading
            helperReadFailed -> HelperUnavailable
            helper == null -> Checking
            !helper.installed -> NeedsHelper
            !helper.identityVerified -> UntrustedHelper
            helper.needsUpdate -> NeedsHelperUpdate
            helper.needsReboot -> NeedsReboot
            !helper.controllable -> HelperUnavailable
            !helper.activated -> NeedsActivation
            device == EarlyRootDeviceSupport.Checking -> Checking
            device == EarlyRootDeviceSupport.Unavailable -> DeviceUnavailable
            device == EarlyRootDeviceSupport.Unsupported -> Unsupported
            else -> Ready
        }
    }
}

/**
 * Whether Settings should offer root before the first unlock.
 *
 * That path only runs DirtyFrag. CVE-2026-99491 and GhostLock both need a live Shizuku shell, which
 * does not exist at the lock screen, so the switch is absent for them rather than shown as a control
 * that cannot succeed. On a kernel that offers both, the switch follows the method the app selects
 * by default. Both tested GKI prebuilts select CVE, because DirtyFrag is patched there. List order
 * does not matter: the target catalog is sorted for display and that sort must not hide the switch
 * on a DirtyFrag-only phone.
 */
internal fun cveIsTheDefaultMethod(kernelRelease: String): Boolean =
    Cve99491Catalog.forKernel(kernelRelease) != null

internal fun showsBeforeUnlockSwitch(
    snapshot: DeviceSnapshot,
    profiles: List<TargetProfile>,
    flavor: KernelSuFlavor,
): Boolean {
    if (AzhlPort.identity.matches(snapshot) || !DfPort.matches(snapshot)) return false
    if (DfPort.firmwareFor(snapshot) == DfPort.fold7Firmware) return false
    if (cveIsTheDefaultMethod(snapshot.kernelRelease)) return false
    if (profiles.isEmpty()) return true
    val matched = profiles.filter { it.flavor == flavor && it.matches(snapshot) }
    if (matched.isEmpty()) return true
    return matched.any(DfCatalog::isDirtyFragPayload)
}
