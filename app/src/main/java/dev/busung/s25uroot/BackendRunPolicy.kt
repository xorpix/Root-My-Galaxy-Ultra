package dev.busung.s25uroot

/** Shared by online, manual, cached and retry runs after their profile is resolved. */
internal fun backendRunRefusal(
    profile: TargetProfile,
    snapshot: DeviceSnapshot,
    selected: KernelSuFlavor,
    loadedInThisBoot: KernelSuFlavor?,
    rootDetected: Boolean,
): String? = when {
    profile.flavor != selected ->
        "The payload contains ${profile.flavor.label}; ${selected.label} is selected. Choose a matching payload."
    !profile.matches(snapshot) ->
        "The payload does not match this model, firmware, kernel and architecture."
    loadedInThisBoot != null || rootDetected ->
        "Root is already active in this boot. Reboot before loading ${selected.label}."
    else -> null
}

/**
 * Entry gate in InstallViewModel.install: only device families with a bundled exact profile pass.
 * Without this A17 branch a selected A17 profile still failed at Destek Kontrolu (Support Check).
 */
internal fun initialSupportRefusal(
    snapshot: DeviceSnapshot,
    hasFlavorChoice: Boolean,
    backendChoiceRequiredText: String,
): String? = when {
    !hasFlavorChoice -> backendChoiceRequiredText
    AzhlPort.identity.matches(snapshot) || DfPort.matches(snapshot) ||
        Cve98260Catalog.matches(snapshot) -> null
    else -> "${AzhlPort.identityRefusal(snapshot)}\n${DfPort.identityRefusal(snapshot)}"
}
