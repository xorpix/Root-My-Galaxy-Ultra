package dev.busung.s25uroot

import java.io.File
import java.security.MessageDigest
import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Test

class Cve98260CatalogTest {
    private fun sha256(bytes: ByteArray) = MessageDigest.getInstance("SHA-256").digest(bytes)
        .joinToString("") { "%02x".format(it) }

    private fun a17Snapshot() = DeviceSnapshot(
        manufacturer = "samsung", model = "SM-A176B", device = "a17x",
        kernelRelease = "5.15.197-android13-3-34492332",
        kernelVersionInfo = "#1 SMP PREEMPT Mon Dec 14 09:45:12 KST 2026", machine = "aarch64",
        buildId = "A176BXXS9DZL2", fingerprint = "samsung/a17x/a17x:17/CP2A.260605.016/A176BXXS9DZL2",
        androidRelease = "17", sdk = 37, abi = "arm64-v8a", pageSize = 4096,
        incremental = "A176BXXS9DZL2",
    )

    @Test fun exactBuildOffersOnlyExperimentalKernelSuBridgeCandidate() {
        val snapshot = a17Snapshot()
        val catalog = File("src/main/assets/df/catalog.json").readBytes()
        val targets = DfCatalog.forDevice(catalog, snapshot)
        assertEquals(1, targets.size)
        val profile = targets.single()
        assertTrue(profile.matches(snapshot))
        assertEquals(KernelSuFlavor.Default, profile.flavor)
        assertEquals("me.weishu.kernelsu", profile.flavor.managerPackage)
        assertEquals(DfCatalog.DF_KSUD_ASSET, profile.kernelSu.url)
        assertEquals(DfCatalog.DF_KSUD_SHA256, profile.kernelSu.sha256)
        assertTrue(DfCatalog.isCve98260Payload(profile))
        assertTrue(DfCatalog.isDfPayload(profile))
        assertFalse(DfCatalog.isDirtyFragPayload(profile))
        assertFalse(DfCatalog.isCve99491Payload(profile))
        assertFalse(DfPort.matches(snapshot))
        assertFalse(showsBeforeUnlockSwitch(snapshot, targets, KernelSuFlavor.Default))
        assertEquals(profile, targets.resolveFor(snapshot, KernelSuFlavor.Default))
        assertNull(initialSupportRefusal(snapshot, hasFlavorChoice = true, backendChoiceRequiredText = "choose backend"))
        assertEquals("choose backend", initialSupportRefusal(snapshot, hasFlavorChoice = false, backendChoiceRequiredText = "choose backend"))
        assertNull(targets.resolveFor(snapshot, KernelSuFlavor.KernelSuNext))
        assertNull(targets.resolveFor(snapshot, KernelSuFlavor.KowSu))
        assertNull(targets.resolveFor(snapshot, KernelSuFlavor.SukiSu))
        assertNull(targets.resolveFor(snapshot, KernelSuFlavor.ReSukiSU))
    }

    @Test fun siblingOrDifferentIdentityNeverMatches() {
        val catalog = File("src/main/assets/df/catalog.json").readBytes()
        val exact = a17Snapshot()
        val variants = listOf(
            exact.copy(incremental = "A176BXXS8DZK5"),
            exact.copy(model = "SM-A176U"),
            exact.copy(device = "a17s"),
            exact.copy(sdk = 36),
            exact.copy(pageSize = 16384),
            exact.copy(abi = "armeabi-v7a"),
            exact.copy(kernelRelease = "5.15.197-android13-8-34343818-abS916BXXSAGZK4"),
        )
        for (v in variants) {
            assertFalse("Unexpected match for $v", Cve98260Catalog.matches(v))
            val targets = DfCatalog.forDevice(catalog, v)
            assertTrue("Variant must not resolve an A17 profile", targets.none { it.matches(v) && DfCatalog.isCve98260Payload(it) })
            assertTrue(!targets.any { DfCatalog.isCve98260Payload(it) })
        }
        assertTrue(Cve98260Catalog.matches(exact))
        val nov = exact.copy(incremental = "A176BXXS8DZK5")
        assertNotNull(initialSupportRefusal(nov, hasFlavorChoice = true, backendChoiceRequiredText = "choose backend"))
    }

    @Test fun profileTamperingIsRejected() {
        val p = Cve98260Catalog.targetProfile()
        Cve98260Catalog.requireExactProfile(p)
        val bad = listOf(
            p.copy(flavor = KernelSuFlavor.KernelSuNext),
            p.copy(exploit = p.exploit.copy(size = p.exploit.size + 1)),
            p.copy(kernelSu = p.kernelSu.copy(url = "asset://azhl/kernelsu/ksud")),
            p.copy(routePolicy = p.routePolicy.copy(attempts = 2)),
            p.copy(firmware = p.firmware?.copy(incremental = "A176BXXS8DZK5")),
            p.copy(profileId = "other"),
        )
        for (b in bad) {
            assertTrue(runCatching { Cve98260Catalog.requireExactProfile(b) }.isFailure)
        }
    }

    @Test fun checkedInAssetsBridgeAndProvenanceMatchPins() {
        val folder = File("src/main/assets/cve98260")
        val exploit = File(folder, "exploit").readBytes()
        assertEquals(Cve98260Catalog.EXPLOIT_SIZE, exploit.size.toLong())
        assertEquals(Cve98260Catalog.EXPLOIT_SHA256, sha256(exploit))

        val profileBytes = File("src/main/assets", Cve98260Catalog.PROFILE_ASSET.removePrefix("asset://")).readBytes()
        assertEquals(Cve98260Catalog.PROFILE_SHA256, sha256(profileBytes))
        val text = profileBytes.toString(Charsets.UTF_8)
        assertTrue(text.contains("release=${Cve98260Catalog.firmware.kernelRelease}\n") || text.contains("release=${Cve98260Catalog.firmware.kernelRelease}\r\n"))
        assertTrue(text.contains("version=#1 SMP PREEMPT Mon Dec 14 09:45:12 KST 2026"))
        assertTrue(Regex("(?m)^verified=0$").containsMatchIn(text.replace("\r", "")))

        val bridgeFile = File("src/main/cpp/cve98260/bridge/dirtyfrag-android13-5.15-kernelsu.ko")
        val bridge = bridgeFile.readBytes()
        assertTrue("bridge bytes must be embedded unchanged in exploit", exploit.containsSubarray(bridge))
        assertFalse(String(exploit, Charsets.ISO_8859_1).contains("ko-syms"))

        val provenance = JSONObject(File(folder, "provenance.json").readText())
        assertEquals(Cve98260Catalog.EXPLOIT_SHA256, provenance.getJSONObject("output").getString("sha256"))
        val bProv = JSONObject(File("src/main/cpp/cve98260/bridge/provenance.json").readText())
        val rec = bProv.getJSONObject("images").getJSONObject(bridgeFile.name)
        assertEquals(bridge.size.toLong(), rec.getLong("size"))
        assertEquals(sha256(bridge), rec.getString("sha256"))
        assertTrue(String(bridge, Charsets.ISO_8859_1).contains("cleanup_module"))
        assertTrue(String(bridge, Charsets.ISO_8859_1).contains("/dev/dfm0"))
    }

    private fun ByteArray.containsSubarray(needle: ByteArray): Boolean {
        if (needle.isEmpty() || needle.size > size) return false
        outer@ for (i in 0..size - needle.size) {
            for (j in needle.indices) if (this[i + j] != needle[j]) continue@outer
            return true
        }
        return false
    }
}
