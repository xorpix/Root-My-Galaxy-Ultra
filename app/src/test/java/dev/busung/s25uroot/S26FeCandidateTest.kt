package dev.busung.s25uroot

import java.io.File
import java.security.MessageDigest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class S26FeCandidateTest {
    private fun catalog() = File("src/main/assets/df/catalog.json").readBytes()

    private val s26fe = DeviceSnapshot(
        manufacturer = "samsung",
        model = "SM-S741B",
        device = "r14s",
        kernelRelease = "6.6.127-android15-8-abogkiS741BXXS4AZL2-4k",
        kernelVersionInfo = "#1 SMP PREEMPT Wed Dec  2 05:16:38 UTC 2026",
        machine = "aarch64",
        buildId = "CP2A.260605.016.S741BXXS4AZL2",
        fingerprint = "samsung/r14sxeea/r14s:17/CP2A.260605.016/S741BXXS4AZL2_OXM4AZL2:user/release-keys",
        androidRelease = "17",
        sdk = 37,
        abi = "arm64-v8a",
        pageSize = 4096,
        incremental = "S741BXXS4AZL2",
    )

    @Test
    fun `exact S26 FE build offers only the KernelSU CVE candidate and binds staging identity`() {
        val targets = DfCatalog.forDevice(catalog(), s26fe)
        assertEquals(1, targets.size)
        val profile = targets.single()

        assertEquals("cve-s26fe-s741bxxs4azl2-kernelsu", profile.profileId)
        assertEquals(KernelSuFlavor.Default, profile.flavor)
        assertTrue(DfCatalog.isCve99491Payload(profile))
        assertFalse(DfCatalog.isDirtyFragPayload(profile))
        assertTrue(profile.matches(s26fe))
        assertEquals(DfCatalog.DF_KSUD_ASSET, profile.kernelSu.url)
        assertEquals(DfCatalog.DF_KSUD_SIZE, profile.kernelSu.size)
        assertEquals(DfCatalog.DF_KSUD_SHA256, profile.kernelSu.sha256)
        assertEquals(Cve99491Catalog.exploitArtifact, profile.exploit)
        assertEquals(Cve99491Catalog.route, profile.routePolicy)

        assertEquals(profile, targets.resolveFor(s26fe, KernelSuFlavor.Default))
        KernelSuFlavor.entries.filter { it != KernelSuFlavor.Default }.forEach { flavor ->
            assertNull("S26 FE 6.6 candidate must not offer ${flavor.label}", targets.resolveFor(s26fe, flavor))
            assertNotNull(backendRunRefusal(profile, s26fe, flavor, null, false))
        }
        assertNull(backendRunRefusal(profile, s26fe, KernelSuFlavor.Default, null, false))
        assertNotNull(backendRunRefusal(profile, s26fe, KernelSuFlavor.Default, null, true))

        val runtime = Cve99491Catalog.profileFor(profile)
        assertNotNull(runtime)
        assertEquals("S741BXXS4AZL2", runtime!!.build)
        assertEquals(s26fe.kernelRelease, runtime.release)

        val assetBytes = File("src/main/assets/${runtime.asset}").readBytes()
        val normalized = assetBytes.toString(Charsets.UTF_8).replace("\r\n", "\n").toByteArray(Charsets.UTF_8)
        val sha = MessageDigest.getInstance("SHA-256").digest(normalized).joinToString("") { "%02x".format(it) }
        assertEquals(runtime.sha256, sha)

        assertEquals(profile, DfCatalog.requireCurrent(catalog(), s26fe, profile))
        assertTrue(susfsTargetFor(s26fe) is SusfsTarget.Unsupported)
        assertFalse(showsBeforeUnlockSwitch(s26fe, targets, KernelSuFlavor.Default))
        assertTrue(profile.displayName.contains("tested=0") || profile.sourceLabel.contains("tested=0"))
    }

    @Test
    fun `S26 FE siblings and any altered identity are refused without DirtyFrag`() {
        val changed = listOf(
            s26fe.copy(model = "SM-S741U"),
            s26fe.copy(model = "SM-S741B/DS"),
            s26fe.copy(device = "m3q"),
            s26fe.copy(incremental = "S741BXXS4AZL3"),
            s26fe.copy(incremental = "S741BOXM4AZL2"),
            s26fe.copy(kernelRelease = "6.6.127-android15-8-abogkiS741USQS4AZL3-4k"),
            s26fe.copy(kernelRelease = "6.6.127-android15-8-abogkiS741BXXS4AZL2-16k"),
            s26fe.copy(sdk = 36),
            s26fe.copy(pageSize = 16384),
            s26fe.copy(abi = "armeabi-v7a"),
            s26fe.copy(manufacturer = "other"),
            s26fe.copy(machine = "x86_64"),
        )
        for (snapshot in changed) {
            val targets = DfCatalog.forDevice(catalog(), snapshot)
            assertTrue("must not match altered identity $snapshot", targets.none { it.matches(snapshot) })
            assertNull("must not resolve on altered identity $snapshot", targets.resolveFor(snapshot, KernelSuFlavor.Default))
            val candidate = DfCatalog.forDevice(catalog(), s26fe).single()
            assertTrue(runCatching { DfCatalog.requireCurrent(catalog(), snapshot, candidate) }.isFailure)
            assertNotNull(backendRunRefusal(candidate, snapshot, KernelSuFlavor.Default, null, false))
        }
        assertNull(Cve99491Catalog.forKernel("6.6.127-android15-8-abogkiS741USQS4AZL3-4k"))
        assertNull(Cve99491Catalog.forKernel("6.6.127-android15-8-p372788d-abogkiF966BXXSECZK2-4k"))
    }
}
