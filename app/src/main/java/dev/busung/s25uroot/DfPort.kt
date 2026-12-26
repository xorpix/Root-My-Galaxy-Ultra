package dev.busung.s25uroot

/**
 * S26 family eligibility for the bundled Android 16 / Linux 6.12 DirtyFrag
 * helper. Model tiers pair with their Build.DEVICE codenames: SM-S942
 * (Snapdragon m1q / Exynos m1s), SM-S947 (m2q / m2s) and SM-S948 (m3q),
 * plus the Japanese carrier models. The Exynos tiers are candidates
 * pending on-device validation.
 */
internal object DfPort {
    private val tierCodenames = mapOf(
        "942" to setOf("m1q", "m1s"),
        "947" to setOf("m2q", "m2s"),
        "948" to setOf("m3q"),
    )
    private val carrierCodenames = mapOf(
        "SC-51G" to "m1q", "SCG36" to "m1q",
        "SC-52G" to "m2q", "SCG38" to "m2q",
        "SC-53G" to "m3q", "SCG37" to "m3q",
    )
    // Includes regional suffixes such as B, U1, W, N, 0, 0V and the Japanese SM models.
    private val tierPattern = Regex("SM-S(942|947|948)[A-Z0-9]{1,2}(?:/DS)?", RegexOption.IGNORE_CASE)
    private val kernelPattern = Regex("6\\.12\\.\\d+-android16-\\d+(?:-\\S+)?")

    /** Exact issue #92 candidate. Other Fold 7 builds are not implied to work. */
    val fold7Firmware = FirmwareRequirement(
        model = "SM-F966B",
        device = "q7q",
        incremental = "F966BXXSECZK2",
        kernelRelease = "6.6.127-android15-8-p372788d-abogkiF966BXXSECZK2-4k",
        sdk = 37,
        abi = "arm64-v8a",
        pageSize = 4096,
    )

    /** Recorded identities keep their existing catalog IDs; other builds get runtime profiles. */
    val firmwares = mapOf(
        "bzig" to FirmwareRequirement(
            model = "SM-S948B",
            device = "m3q",
            incremental = "S948BXXS4BZIG",
            kernelRelease = "6.12.69-android16-6-pb4d3caf-abogkiS948BXXS4BZIG-4k",
            sdk = 37,
            abi = "arm64-v8a",
            pageSize = 4096,
        ),
        "bzid" to FirmwareRequirement(
            model = "SM-S948W",
            device = "m3q",
            incremental = "S948WVLU4BZID",
            // The Canadian inventory reports this U-series kernel; retain it verbatim.
            kernelRelease = "6.12.69-android16-6-pee899be-abogkiS948USQU4BZID-4k",
            sdk = 37,
            abi = "arm64-v8a",
            pageSize = 4096,
        ),
    )

    private fun expectedCodenames(model: String): Set<String>? =
        carrierCodenames[model.uppercase()]?.let { setOf(it) } ?: tierPattern.matchEntire(model)
            ?.groupValues?.get(1)?.let { tierCodenames[it] }

    private fun isFamilyModel(model: String): Boolean = expectedCodenames(model) != null

    private fun isFamilyIdentity(model: String, device: String): Boolean =
        expectedCodenames(model)?.any { it.equals(device, ignoreCase = true) } == true

    private fun isFold7(snapshot: DeviceSnapshot): Boolean =
        snapshot.model.equals(fold7Firmware.model, ignoreCase = true) &&
            snapshot.device.equals(fold7Firmware.device, ignoreCase = true) &&
            snapshot.incremental == fold7Firmware.incremental &&
            snapshot.kernelRelease == fold7Firmware.kernelRelease &&
            snapshot.sdk >= 36 && snapshot.abi == fold7Firmware.abi &&
            snapshot.pageSize == fold7Firmware.pageSize

    /** Recognizes the family even when a generic profile omits its firmware requirement. */
    fun isTargetDevice(snapshot: DeviceSnapshot): Boolean =
        isFamilyModel(snapshot.model) || tierCodenames.values.any { codenames -> snapshot.device in codenames } ||
            snapshot.model.equals(fold7Firmware.model, ignoreCase = true) ||
            snapshot.device.equals(fold7Firmware.device, ignoreCase = true)

    private fun supportsIdentity(
        model: String, device: String, incremental: String, kernelRelease: String,
        sdk: Int, abi: String, pageSize: Long,
    ): Boolean = isFamilyIdentity(model, device) && incremental.isNotBlank() &&
        sdk >= 36 && abi == "arm64-v8a" && pageSize == 4096L && kernelPattern.matches(kernelRelease)

    fun supports(firmware: FirmwareRequirement): Boolean = firmware != AzhlPort.identity &&
        (firmware == fold7Firmware || supportsIdentity(firmware.model, firmware.device, firmware.incremental,
            firmware.kernelRelease, firmware.sdk, firmware.abi, firmware.pageSize))

    fun matches(snapshot: DeviceSnapshot): Boolean =
        snapshot.manufacturer.equals("samsung", ignoreCase = true) && snapshot.machine == "aarch64" &&
            !AzhlPort.identity.matches(snapshot) &&
            (isFold7(snapshot) || supportsIdentity(snapshot.model, snapshot.device, snapshot.incremental,
                snapshot.kernelRelease, snapshot.sdk, snapshot.abi, snapshot.pageSize))

    /** Bind every generated profile, cache and retry to the complete observed identity. */
    fun firmwareFor(snapshot: DeviceSnapshot): FirmwareRequirement? = when {
        isFold7(snapshot) -> fold7Firmware
        !matches(snapshot) -> null
        else -> FirmwareRequirement(snapshot.model, snapshot.device, snapshot.incremental, snapshot.kernelRelease,
            snapshot.sdk, snapshot.abi, snapshot.pageSize)
    }

    fun identityRefusal(snapshot: DeviceSnapshot): String? =
        if (matches(snapshot)) null else
            "DirtyFrag requires a Samsung Galaxy S26 family device or the recorded Fold 7 candidate " +
                "(SM-F966B/q7q/F966BXXSECZK2), ARM64 with 4 KB pages, Android API 36 or newer, " +
                "a non-empty firmware ID and a matching GKI kernel."
}
