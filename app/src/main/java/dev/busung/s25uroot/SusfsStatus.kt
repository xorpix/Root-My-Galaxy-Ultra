package dev.busung.s25uroot

import org.json.JSONObject

internal enum class SusfsState { Active, Partial, Absent, Unavailable }

private const val UNANSWERED_STATUS = 126
private const val SYSCALL_EINVAL = -22L

internal val requiredSusfsFeatures = setOf(
    "CONFIG_KSU_SUSFS_SUS_PATH",
    "CONFIG_KSU_SUSFS_SUS_MOUNT",
    "CONFIG_KSU_SUSFS_SUS_KSTAT",
    "CONFIG_KSU_SUSFS_SPOOF_UNAME",
    "CONFIG_KSU_SUSFS_ENABLE_LOG",
    "CONFIG_KSU_SUSFS_HIDE_KSU_SUSFS_SYMBOLS",
    "CONFIG_KSU_SUSFS_SPOOF_CMDLINE_OR_BOOTCONFIG",
    "CONFIG_KSU_SUSFS_OPEN_REDIRECT",
    "CONFIG_KSU_SUSFS_SUS_MAP",
)

internal data class SusfsStatus(
    val state: SusfsState,
    val version: String = "",
    val variant: String = "",
    val features: Set<String> = emptySet(),
    val detail: String,
    val report: String = "",
)

/** All three native replies must succeed; a partial reply prevents a second load. */
internal fun parseSusfsStatus(output: String, exitCode: Int): SusfsStatus = runCatching {
    val json = JSONObject(output.lineSequence().last { it.trim().startsWith("{") })
    require(json.getInt("schema") == 1)
    val available = json.getBoolean("available")
    val queries = json.getJSONObject("queries")
    val replies = listOf("version", "variant", "features").map { queries.getJSONObject(it) }
    val success = replies.all { it.getLong("syscall") == 0L && it.getInt("error") == 0 && it.getBoolean("terminated") }
    val version = json.getString("version")
    val variant = json.getString("variant")
    val array = json.getJSONArray("features")
    val features = (0 until array.length()).map { array.getString(it) }.toSet()
    val answered = version.isNotEmpty() || variant.isNotEmpty() || features.isNotEmpty() ||
        replies.any { it.getInt("error") != UNANSWERED_STATUS }
    val missing = requiredSusfsFeatures - features
    val active = exitCode == 0 && available && success &&
        version.matches(Regex("v?2\\.\\d+\\.\\d+")) && variant.isNotBlank() && missing.isEmpty()
    // A denied request or a success without a reply leaves the interface state unknown.
    val unhandled = replies.all { it.getBoolean("terminated") && it.getLong("syscall") == SYSCALL_EINVAL }
    val state = when {
        active -> SusfsState.Active
        answered -> SusfsState.Partial
        exitCode == 1 && !available && unhandled -> SusfsState.Absent
        else -> SusfsState.Unavailable
    }
    SusfsStatus(
        state, version, variant, features,
        when (state) {
            SusfsState.Active -> "$version $variant · ${requiredSusfsFeatures.size} standard features available"
            SusfsState.Partial -> if (missing.isNotEmpty()) "SusFS replied, but these features are missing: ${missing.joinToString()}. Fully reboot before another load."
                else "SusFS returned an incomplete response. Fully reboot before another load."
            SusfsState.Absent -> "SusFS is not active in this boot."
            SusfsState.Unavailable -> "Couldn't determine SusFS status."
        },
        output,
    )
}.getOrElse {
    SusfsStatus(SusfsState.Unavailable, detail = "The status helper did not return a valid report (exit $exitCode).", report = output)
}

/** Whether this hardware can use the shared Samsung Android 16 / 6.12 bundle. */
internal sealed interface SusfsTarget {
    data object Supported : SusfsTarget
    data class Unsupported(val reason: String) : SusfsTarget
}

private val susfsFamilyModel =
    Regex("SM-S94[278][A-Z0-9]{1,2}(?:/DS)?|SC-51G|SCG36|SC-52G|SCG38|SC-53G|SCG37", RegexOption.IGNORE_CASE)
private val susfsFamilyDevices = setOf("m1q", "m1s", "m2q", "m2s", "m3q")
private val susfsKernelSeries = Regex("6\\.12\\.[0-9]+-android16-[0-9]+(?:[-+].*)?")

/** No firmware/model-specific profile is needed; the native loader resolves runtime symbols. */
internal fun susfsTargetFor(device: DeviceSnapshot): SusfsTarget {
    if (!device.manufacturer.equals("samsung", ignoreCase = true)) {
        return SusfsTarget.Unsupported("SusFS is built for Samsung devices.")
    }
    if (!susfsFamilyModel.matches(device.model) && device.device !in susfsFamilyDevices) {
        return SusfsTarget.Unsupported("SusFS is built for the Samsung Galaxy S26 family.")
    }
    if (device.machine != "aarch64" || device.abi != "arm64-v8a" || device.pageSize != 4096L) {
        return SusfsTarget.Unsupported("SusFS requires an ARM64 kernel with 4 KB pages.")
    }
    return susfsKernelIssue(device.kernelRelease)?.let { SusfsTarget.Unsupported(it) }
        ?: SusfsTarget.Supported
}

internal fun susfsKernelIssue(release: String): String? =
    if (susfsKernelSeries.matches(release)) null
    else "SusFS requires an Android 16 / Linux 6.12 kernel. Reported kernel: $release."
