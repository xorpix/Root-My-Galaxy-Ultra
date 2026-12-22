package dev.busung.s25uroot

import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Test

class SusfsStatusTest {
    private fun reply(error: Int = 0, syscall: Long = 0, terminated: Boolean = true) =
        JSONObject().put("error", error).put("syscall", syscall).put("terminated", terminated)
    private fun live() = JSONObject().put("schema", 1).put("available", true)
        .put("version", "v2.4.0").put("variant", "GKI")
        .put("features", JSONArray(requiredSusfsFeatures.toList()))
        .put("queries", JSONObject().put("version", reply()).put("variant", reply()).put("features", reply()))
    private fun unanswered(syscall: Long = -22L) = JSONObject().put("schema", 1).put("available", false)
        .put("version", "").put("variant", "").put("features", JSONArray())
        .put("queries", JSONObject()
            .put("version", reply(126, syscall))
            .put("variant", reply(126, syscall))
            .put("features", reply(126, syscall)))

    @Test fun requiresAllNativeRepliesAndStandardFeatures() {
        assertEquals(SusfsState.Active, parseSusfsStatus(live().toString(), 0).state)
        val partial = live().put("features", JSONArray(requiredSusfsFeatures.toList().dropLast(1)))
        assertEquals(SusfsState.Partial, parseSusfsStatus(partial.toString(), 0).state)
    }
    @Test fun missingReplyIsNeverActiveEvenIfAvailableClaimsTrue() {
        val json = live()
        json.getJSONObject("queries").put("features", reply(error = 126))
        assertEquals(SusfsState.Partial, parseSusfsStatus(json.toString(), 0).state)
    }
    @Test fun unterminatedReplyPreventsSuccess() {
        val json = live()
        json.getJSONObject("queries").put("version", reply(terminated = false))
        assertEquals(SusfsState.Partial, parseSusfsStatus(json.toString(), 0).state)
    }
    @Test fun nonzeroExitAndKernelErrorPreventSuccess() {
        assertEquals(SusfsState.Partial, parseSusfsStatus(live().toString(), 1).state)
        val json = live()
        json.getJSONObject("queries").put("features", reply(error = -12))
        assertEquals(SusfsState.Partial, parseSusfsStatus(json.toString(), 1).state)
    }
    @Test fun unhandledRebootAbiMeansAbsent() {
        val json = unanswered()
        assertEquals(SusfsState.Absent, parseSusfsStatus(json.toString(), 1).state)
        json.getJSONObject("queries").put("version", reply(126, -11))
        assertEquals(SusfsState.Unavailable, parseSusfsStatus(json.toString(), 1).state)
    }
    @Test fun permissionDenialAndEmptySuccessAreInconclusive() {
        for (result in listOf(-1L, 0L)) {
            val mixed = unanswered()
            mixed.getJSONObject("queries").put("version", reply(126, result))
            for (json in listOf(unanswered(result), mixed)) {
                val status = parseSusfsStatus(json.toString(), 1)
                assertEquals("syscall result $result", SusfsState.Unavailable, status.state)
                assertEquals("Couldn't determine SusFS status.", status.detail)
            }
        }
    }
    @Test fun replyDataAlonePreventsAbsence() {
        val replies = listOf(
            unanswered().put("version", "v2.4.0"),
            unanswered().put("variant", "GKI"),
            unanswered().put("features", JSONArray(listOf("CONFIG_KSU_SUSFS_SUS_PATH"))),
        )
        for (json in replies) {
            assertEquals(SusfsState.Partial, parseSusfsStatus(json.toString(), 1).state)
        }
    }
    @Test fun claimedAvailabilityWithUnansweredQueriesIsInconclusive() {
        val json = unanswered().put("available", true)
        assertEquals(SusfsState.Unavailable, parseSusfsStatus(json.toString(), 1).state)
    }
    @Test fun malformedMissingOrWrongSchemaIsUnavailable() {
        assertEquals(SusfsState.Unavailable, parseSusfsStatus("Killed", 137).state)
        assertEquals(SusfsState.Unavailable, parseSusfsStatus(live().put("schema", 2).toString(), 0).state)
        val json = live(); json.getJSONObject("queries").remove("variant")
        assertEquals(SusfsState.Unavailable, parseSusfsStatus(json.toString(), 0).state)
    }
    @Test fun warningsDoNotHideTheFinalJsonReport() {
        assertEquals(SusfsState.Active, parseSusfsStatus("su warning\n${live()}\n", 0).state)
    }
    @Test fun emptyOrUnexpectedVersionNeverMeansActive() {
        assertEquals(SusfsState.Partial, parseSusfsStatus(live().put("version", "").toString(), 0).state)
        assertEquals(SusfsState.Partial, parseSusfsStatus(live().put("version", "garbage").toString(), 0).state)
    }
    private fun device() = DeviceSnapshot("samsung", "SM-S948B", "m3q", "6.12.69-android16-6-pb4d3caf-abogkiS948BXXS4BZIG-4k", "version", "aarch64", "BZIG", "fp", "17", 37, "arm64-v8a", 4096)
    private fun bzid() = device().copy(model = "SM-S948W", incremental = "S948WVLU4BZID", kernelRelease = "6.12.69-android16-6-pee899be-abogkiS948USQU4BZID-4k")
    @Test fun sharedBundleServesAllS26UltraRegions() {
        val regions = listOf(
            device(), bzid(),
            device().copy(model = "SM-S948N", incremental = "S948NKSS4BZIG",
                kernelRelease = "6.12.69-android16-6-pb4d3caf-abogkiS948NKSS4BZIG-4k"),
            device().copy(model = "SM-S948B/DS"),
            device().copy(model = "SM-S948U1"),
            device().copy(model = "SC-53G"),
            device().copy(model = "SCG37"),
            device().copy(model = "SM-S942U", device = "m1q", incremental = "S942USQS7BZL5",
                kernelRelease = "6.12.69-android16-6-p84ec37b-abogkiS942USQS7BZL5-4k"),
            device().copy(model = "SM-S947U", device = "m2q", incremental = "S947USQS7BZL5",
                kernelRelease = "6.12.69-android16-6-p84ec37b-abogkiS947USQS7BZL5-4k"),
            device().copy(model = "SC-51G", device = "m1q"),
            device().copy(model = "SCG38", device = "m2q"),
        )
        regions.forEach { assertEquals(it.model, SusfsTarget.Supported, susfsTargetFor(it)) }
        val bundle = JSONObject(java.io.File("src/main/assets/susfs/bundle.json").readText())
        assertFalse(bundle.has("model"))
        assertFalse(bundle.has("firmware"))
        assertFalse(bundle.has("kernelRelease"))
    }
    @Test fun unknownFirmwareAndPatchRevisionsDoNotNeedAnAllowlistEntry() {
        listOf("6.12.70-android16-6-newvendor-4k", "6.12.69-android16-7-custom",
            device().kernelRelease.replace("BZIG", "BZJA"),
            device().kernelRelease.replace("BZIG", "BZK1")).forEach { release ->
            assertEquals(release, SusfsTarget.Supported, susfsTargetFor(device().copy(kernelRelease = release)))
        }
    }
    @Test fun novemberBzk1UsesTheSharedBundleAcrossRegionalModels() {
        val bzk1 = device().copy(model = "SM-S948N", incremental = "S948NKSS6BZK1",
            kernelRelease = "6.12.69-android16-6-p342046c-abogkiS948NKSS6BZK1-4k")
        assertEquals(SusfsTarget.Supported, susfsTargetFor(bzk1))
        // Synthetic regional identities exercise the same November kernel-family rule.
        listOf("SM-S948B", "SM-S948B/DS", "SM-S948U", "SM-S948U1", "SM-S948W",
            "SM-S9480", "SM-S9480V", "SM-S948Q", "SM-S948Z", "SM-S948C",
            "SM-S948D", "SM-S948J", "SC-53G", "SCG37").forEachIndexed { index, model ->
            val regional = bzk1.copy(model = model, incremental = "november-fixture-$index",
                kernelRelease = "6.12.69-android16-6-november-fixture-$index-4k")
            assertEquals(model, SusfsTarget.Supported, susfsTargetFor(regional))
        }
    }
    @Test fun differentHardwareAndKernelSeriesAreRefused() {
        listOf(device().copy(model = "SM-S918B", device = "dm1q"),
            device().copy(pageSize = 16384), device().copy(abi = "x86_64"),
            device().copy(machine = "x86_64"), device().copy(manufacturer = "google"),
            device().copy(kernelRelease = "5.15.0-android13"),
            device().copy(kernelRelease = "6.6.30-android15-8-vendor"),
            device().copy(kernelRelease = "6.12.70-android17-1-vendor"),
            device().copy(kernelRelease = "6.12.69-custom"),
        ).forEach { assertTrue(it.toString(), susfsTargetFor(it) is SusfsTarget.Unsupported) }
    }
}
