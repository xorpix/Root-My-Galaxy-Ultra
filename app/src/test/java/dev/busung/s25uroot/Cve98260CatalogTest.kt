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

    @Test fun exactBuildOffersAllFiveExperimentalBackendCandidates() {
        val snapshot = a17Snapshot()
        val catalog = File("src/main/assets/df/catalog.json").readBytes()
        val targets = DfCatalog.forDevice(catalog, snapshot)
        assertEquals(5, targets.size)
        assertEquals(5, targets.map { it.profileId }.toSet().size)
        assertEquals(KernelSuFlavor.entries.toSet(), targets.map { it.flavor }.toSet())
        assertEquals(5, targets.map { it.kernelSu.sha256 }.toSet().size)
        assertEquals(5, targets.map { it.kernelSu.url }.toSet().size)

        assertFalse(DfPort.matches(snapshot))
        assertFalse(showsBeforeUnlockSwitch(snapshot, targets, KernelSuFlavor.Default))
        assertNull(initialSupportRefusal(snapshot, hasFlavorChoice = true, backendChoiceRequiredText = "choose backend"))
        assertEquals("choose backend", initialSupportRefusal(snapshot, hasFlavorChoice = false, backendChoiceRequiredText = "choose backend"))

        for (profile in targets) {
            val spec = Cve98260Catalog.specFor(profile.flavor)
            assertTrue(profile.matches(snapshot))
            assertEquals("asset://cve98260/ksud/${profile.flavor.id}", profile.kernelSu.url)
            assertEquals(spec.ksudSize, profile.kernelSu.size)
            assertEquals(spec.ksudSha256, profile.kernelSu.sha256)
            assertTrue(profile.kernelSu.url != DfCatalog.DF_KSUD_ASSET)
            assertTrue(profile.kernelSu.sha256 != DfCatalog.DF_KSUD_SHA256)
            assertEquals(azhlReleaseVersion(profile.flavor), profile.kernelSuVersion)
            assertEquals(azhlDriverVersion(profile.flavor), spec.driverVersion)
            assertEquals(7, spec.uapi)
            assertTrue(spec.manager.versionCode > 0L)
            assertTrue(spec.manager.downloadUrl.startsWith("https://"))
            assertTrue(spec.manager.officialBuildUrl.startsWith("https://"))
            assertTrue(DfCatalog.isCve98260Payload(profile))
            assertTrue(DfCatalog.isDfPayload(profile))
            assertFalse(DfCatalog.isDirtyFragPayload(profile))
            assertFalse(DfCatalog.isCve99491Payload(profile))
            assertEquals(profile, targets.resolveFor(snapshot, profile.flavor))
            assertFalse(showsBeforeUnlockSwitch(snapshot, targets, profile.flavor))
            Cve98260Catalog.requireExactProfile(profile)
        }
        assertEquals(targets.first { it.flavor == KernelSuFlavor.Default }, Cve98260Catalog.targetProfile())
        assertEquals("cve-98260-a17-dzl2-kernelsu", Cve98260Catalog.targetProfile().profileId)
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
        for (flavor in Cve98260Catalog.supportedFlavors) {
            val p = Cve98260Catalog.targetProfile(flavor)
            Cve98260Catalog.requireExactProfile(p)
            val otherFlavor = if (flavor == KernelSuFlavor.Default) KernelSuFlavor.KernelSuNext else KernelSuFlavor.Default
            val h = p.kernelSu.sha256!!
            val flippedHash = (if (h[0] == 'a') 'b' else 'a') + h.substring(1)
            val bad = listOf(
                p.copy(flavor = otherFlavor),
                p.copy(exploit = p.exploit.copy(size = p.exploit.size + 1)),
                p.copy(kernelSu = p.kernelSu.copy(url = "asset://azhl/${p.flavor.id}/ksud")),
                p.copy(kernelSu = p.kernelSu.copy(url = DfCatalog.DF_KSUD_ASSET)),
                p.copy(kernelSu = p.kernelSu.copy(size = p.kernelSu.size + 1)),
                p.copy(kernelSu = p.kernelSu.copy(sha256 = flippedHash)),
                p.copy(routePolicy = p.routePolicy.copy(attempts = 2)),
                p.copy(firmware = p.firmware?.copy(incremental = "A176BXXS8DZK5")),
                p.copy(profileId = "other"),
                p.copy(kernelSuVersion = "9.9.9"),
            )
            for (b in bad) {
                assertTrue("Tampered ${p.flavor.id} profile must be refused", runCatching { Cve98260Catalog.requireExactProfile(b) }.isFailure)
            }
        }
    }

    @Test fun checkedInAssetsBridgesDaemonsAndProvenanceMatchPins() {
        val folder = File("src/main/assets/cve98260")
        val exploit = File(folder, "exploit").readBytes()
        assertEquals(Cve98260Catalog.EXPLOIT_SIZE, exploit.size.toLong())
        assertEquals(Cve98260Catalog.EXPLOIT_SHA256, sha256(exploit))
        assertFalse(String(exploit, Charsets.ISO_8859_1).contains("ko-syms"))
        assertFalse(String(exploit, Charsets.ISO_8859_1).contains("allow_shell"))

        val profileBytes = File("src/main/assets", Cve98260Catalog.PROFILE_ASSET.removePrefix("asset://")).readBytes()
        assertEquals(Cve98260Catalog.PROFILE_SHA256, sha256(profileBytes))
        val text = profileBytes.toString(Charsets.UTF_8).replace("\r", "")
        assertTrue(text.contains("release=${Cve98260Catalog.firmware.kernelRelease}\n"))
        assertTrue(text.contains("version=#1 SMP PREEMPT Mon Dec 14 09:45:12 KST 2026"))
        assertTrue(Regex("(?m)^verified=0$").containsMatchIn(text))

        val manifest = JSONObject(File(folder, "backends-manifest.json").readText())
        assertEquals("android13-5.15", manifest.getString("kmi"))
        val flavorsJson = manifest.getJSONObject("flavors")
        assertEquals(5, flavorsJson.length())
        val bridgesJson = manifest.getJSONObject("bridges")

        val bProv = JSONObject(File("src/main/cpp/cve98260/bridge/provenance.json").readText())
        for (spec in Cve98260Catalog.backends) {
            val flavor = spec.flavor
            val ksudFile = File("src/main/assets", spec.ksudAssetPath)
            assertTrue("Missing A17 daemon asset ${ksudFile.path}", ksudFile.isFile)
            val ksud = ksudFile.readBytes()
            assertEquals(spec.ksudSize, ksud.size.toLong())
            assertEquals(spec.ksudSha256, sha256(ksud))
            assertFalse("A17 daemon must not be diabl0w df/ksud", spec.ksudSha256 == DfCatalog.DF_KSUD_SHA256)
            val sharedAzhl = File("src/main/assets/azhl/${flavor.id}/ksud").readBytes()
            assertFalse("A17 daemon must not be the shared 6.12 azhl daemon", ksud.contentEquals(sharedAzhl))

            val entry = flavorsJson.getJSONObject(flavor.id)
            assertEquals(spec.ksudAssetPath, entry.getString("ksudAsset"))
            assertEquals(spec.ksudSize, entry.getJSONObject("ksud").getLong("size"))
            assertEquals(spec.ksudSha256, entry.getJSONObject("ksud").getString("sha256"))
            assertEquals(spec.driverVersion, entry.getInt("version"))
            assertEquals(spec.uapi, entry.getInt("uapi"))

            val bridgeName = "dirtyfrag-android13-5.15-${flavor.id}.ko"
            val bridgeFile = File("src/main/cpp/cve98260/bridge", bridgeName)
            val bridge = bridgeFile.readBytes()
            assertTrue("Bridge $bridgeName bytes must be embedded unchanged in exploit", exploit.containsSubarray(bridge))
            assertTrue(String(bridge, Charsets.ISO_8859_1).contains("cleanup_module"))
            assertTrue(String(bridge, Charsets.ISO_8859_1).contains("/dev/dfm0"))
            assertTrue(String(bridge, Charsets.ISO_8859_1).contains("vermagic=5.15.202"))

            val rec = bProv.getJSONObject("images").getJSONObject(bridgeName)
            assertEquals(bridge.size.toLong(), rec.getLong("size"))
            assertEquals(sha256(bridge), rec.getString("sha256"))
            val mRec = bridgesJson.getJSONObject(bridgeName)
            assertEquals(bridge.size.toLong(), mRec.getLong("size"))
            assertEquals(sha256(bridge), mRec.getString("sha256"))
        }

        val tclean = File("src/main/cpp/cve98260/bridge/a17tclean.ko").readBytes()
        assertTrue("a17tclean.ko bytes must be embedded unchanged in exploit", exploit.containsSubarray(tclean))
        assertTrue(String(tclean, Charsets.ISO_8859_1).contains("cleanup_module"))
        assertTrue(String(tclean, Charsets.ISO_8859_1).contains("a17tclean"))
        val tRec = bProv.getJSONObject("images").getJSONObject("a17tclean.ko")
        assertEquals(tclean.size.toLong(), tRec.getLong("size"))
        assertEquals(sha256(tclean), tRec.getString("sha256"))
        val tMRec = bridgesJson.getJSONObject("a17tclean.ko")
        assertEquals(tclean.size.toLong(), tMRec.getLong("size"))
        assertEquals(sha256(tclean), tMRec.getString("sha256"))

        val provenance = JSONObject(File(folder, "provenance.json").readText())
        assertEquals(Cve98260Catalog.EXPLOIT_SHA256, provenance.getJSONObject("output").getString("sha256"))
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
