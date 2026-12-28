package dev.busung.s25uroot.d2.setup;

import dev.experimental.rmgu.d2.D2Protocol;
import org.junit.Test;
import java.io.ByteArrayOutputStream;
import java.io.DataOutputStream;
import java.io.IOException;
import java.util.Arrays;
import java.util.concurrent.atomic.AtomicLong;
import static org.junit.Assert.*;

public class TrustPersistenceTest {
    private static final String PLATFORM = "11".repeat(120), OWN = "22".repeat(120), FOREIGN = "33".repeat(120);
    private static final String BOOT_A = "kernel-aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa";
    private static final String BOOT_B = "kernel-bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb";

    private byte[] header() throws Exception {
        ByteArrayOutputStream bytes = new ByteArrayOutputStream();
        DataOutputStream out = new DataOutputStream(bytes);
        out.write(new byte[]{65, 66, 88, 0, 0x10, 0x32});
        out.writeShort(65535);
        out.writeUTF("packages");
        out.writeByte(0x33);
        out.writeShort(0);
        out.writeByte(0x11);
        return bytes.toByteArray();
    }
    private AbxDocument.Element element(String name) { return new AbxDocument.Element(name); }
    private void str(AbxDocument.Element e, String name, String value) { e.attributes.add(new AbxDocument.Token(15, 2, name, value)); }
    private AbxDocument.Element cert(int index, String key, Integer flags) {
        AbxDocument.Element c = element("cert");
        c.intAttr("index", index);
        if (key != null) str(c, "key", key);
        if (flags != null) c.intAttr("flags", flags);
        return c;
    }
    private AbxDocument.Element sig(int index, String key) {
        AbxDocument.Element s = element("sigs");
        s.intAttr("count", 1);
        s.contents.add(cert(index, key, null));
        return s;
    }
    private byte[] fixture(boolean foreignPast, boolean withOwn) throws Exception {
        AbxDocument d = AbxDocument.decode(header());
        for (int i = 0; i < 20; i++) {
            AbxDocument.Element p = element("package");
            str(p, "name", i == 1 ? D2Protocol.CONTROLLER : "example.p" + i);
            p.intAttr("userId", 10000 + i);
            p.contents.add(sig(i == 1 ? 1 : i == 2 ? 2 : 0, i == 0 ? PLATFORM : i == 1 ? OWN : i == 2 ? FOREIGN : null));
            d.root.contents.add(p);
        }
        AbxDocument.Element user = element("shared-user");
        str(user, "name", "android.uid.system");
        user.intAttr("userId", 1000);
        AbxDocument.Element signatures = sig(0, null);
        AbxDocument.Element past = element("pastSigs");
        past.intAttr("count", 0);
        if (foreignPast) { past.contents.add(cert(2, null, 7)); past.attr("count").integer(1); }
        signatures.contents.add(past);
        user.contents.add(signatures);
        d.root.contents.add(user);
        byte[] base = d.encode();
        return withOwn ? new PackageTrust(base).add(OWN) : base;
    }

    private static int ownedCount(byte[] bytes, String key) throws Exception { return new PackageTrust(bytes).ownedCount(key); }

    /** In-memory registry model whose disk bytes can be rewritten by stale in-memory Package Manager state. */
    private static final class FakeStore implements TrustPersistence.Store {
        byte[] disk;
        byte[] pmsMemory;
        int replaceAttempts, replaceCalls, replaceFailuresRemaining, ignoredWritesRemaining;
        boolean verifyDiskOnReplace = true;

        FakeStore(byte[] initial, byte[] pmsMemory) { this.disk = initial.clone(); this.pmsMemory = pmsMemory.clone(); }

        @Override public byte[] read() { return disk.clone(); }

        @Override public void replace(byte[] expectedOriginal, byte[] patched) throws IOException {
            replaceAttempts++;
            if (!Arrays.equals(disk, expectedOriginal))
                throw new IOException("Package Manager changed the registry during setup; original was not replaced");
            if (replaceFailuresRemaining > 0) {
                replaceFailuresRemaining--;
                throw new IOException("Package Manager changed the registry during setup; original was not replaced");
            }
            if (ignoredWritesRemaining > 0) { ignoredWritesRemaining--; return; }
            replaceCalls++;
            disk = patched.clone();
            if (verifyDiskOnReplace && !Arrays.equals(disk, patched)) throw new IOException("Registry changed after commit");
        }
    }

    @Test public void activeRequiresTrustOnDiskFromAnEarlierKernelBoot() {
        assertFalse(TrustPersistence.isActive(false, BOOT_A, BOOT_B));
        assertFalse(TrustPersistence.isActive(true, null, BOOT_B));
        assertFalse(TrustPersistence.isActive(true, "", BOOT_B));
        assertFalse(TrustPersistence.isActive(true, "unknown", BOOT_B));
        assertFalse(TrustPersistence.isActive(true, BOOT_B, BOOT_B));
        assertFalse(TrustPersistence.isActive(true, BOOT_A, null));
        assertTrue(TrustPersistence.isActive(true, BOOT_A, BOOT_B));
    }

    @Test public void ensureAddedOnceIsIdempotentWhenTrustIsAlreadyOnDisk() throws Exception {
        FakeStore store = new FakeStore(fixture(true, true), fixture(true, true));
        assertFalse(TrustPersistence.ensureAddedOnce(store, OWN));
        assertEquals(0, store.replaceCalls);
        assertEquals(2, ownedCount(store.disk, OWN));
    }

    @Test public void ensureAddedOncePatchesMissingTrustAndPreservesForeignHistory() throws Exception {
        FakeStore store = new FakeStore(fixture(true, false), fixture(true, false));
        assertTrue(TrustPersistence.ensureAddedOnce(store, OWN));
        assertEquals(1, store.replaceCalls);
        assertEquals(2, ownedCount(store.disk, OWN));
        assertEquals(1, ownedCount(store.disk, FOREIGN));
        assertFalse(TrustPersistence.ensureAddedOnce(store, OWN));
        assertEquals(1, store.replaceCalls);
    }

    @Test public void ensureAddedOnceDetectsAnIgnoredWrite() throws Exception {
        FakeStore store = new FakeStore(fixture(true, false), fixture(true, false));
        store.ignoredWritesRemaining = 5;
        try {
            TrustPersistence.ensureAddedOnce(store, OWN);
            fail("Ignored write must not be reported as verified on disk");
        } catch (IOException expected) {}
        assertEquals(0, ownedCount(store.disk, OWN));
    }

    @Test public void settleRepairsRepeatedPackageManagerOverwritesAndVerifiesFinalPass() throws Exception {
        byte[] clean = fixture(true, false);
        FakeStore store = new FakeStore(clean, clean);
        int[] sleeps = {0};
        TrustPersistence.Sleeper pmsOverwriter = millis -> {
            sleeps[0]++;
            // Package Manager flushes its older in-memory signature table during settle passes 1 and 3.
            if (sleeps[0] == 1 || sleeps[0] == 3) store.disk = store.pmsMemory.clone();
        };
        TrustPersistence.settle(true, store, OWN, 5, 100L, pmsOverwriter);
        assertEquals(2, ownedCount(store.disk, OWN));
        assertEquals(4, sleeps[0]);
        assertTrue("Expected repair writes for each overwrite", store.replaceCalls >= 3);
    }

    @Test public void settleRetriesRacedConcurrentRegistryChanges() throws Exception {
        byte[] clean = fixture(true, false);
        FakeStore store = new FakeStore(clean, clean);
        store.replaceFailuresRemaining = 2; // PMS renames packages.xml just before our rename twice.
        TrustPersistence.settle(true, store, OWN, 4, 10L, millis -> {});
        assertEquals(2, ownedCount(store.disk, OWN));
        assertEquals(3, store.replaceAttempts); // two raced attempts plus one successful write; pass 4 sees it on disk
        assertEquals(1, store.replaceCalls);
    }

    @Test public void settleDoesNotSucceedIfFinalPassStillCannotRetainTrust() throws Exception {
        byte[] clean = fixture(true, false);
        FakeStore store = new FakeStore(clean, clean);
        TrustPersistence.Sleeper lastWriteLosesToPms = new TrustPersistence.Sleeper() {
            int calls;
            @Override public void sleep(long millis) {
                calls++;
                if (calls == 3) {
                    // Right before the final verification pass, PMS overwrites packages.xml with stale state,
                    // and our repair attempt in that final pass is rejected too.
                    store.disk = store.pmsMemory.clone();
                    store.replaceFailuresRemaining = 1;
                }
            }
        };
        try {
            TrustPersistence.settle(true, store, OWN, 4, 50L, lastWriteLosesToPms);
            fail("Final pass failure must be thrown");
        } catch (IOException expected) {}
        assertEquals(0, ownedCount(store.disk, OWN));
    }

    @Test public void watchdogRepairsFirstPassBeforeSleeping() throws Exception {
        byte[] clean = fixture(true, false);
        byte[] patched = new PackageTrust(clean).add(OWN);
        FakeStore store = new FakeStore(patched, clean);
        AtomicLong now = new AtomicLong(0);
        // PMS writes stale settings between our last settle pass and watchdog start; watchdog must fix it at t=0.
        store.disk = store.pmsMemory.clone();
        long[] firstRepairAt = {-1};
        TrustPersistence.Store tracking = new TrustPersistence.Store() {
            @Override public byte[] read() { return store.read(); }
            @Override public void replace(byte[] a, byte[] b) throws Exception {
                if (firstRepairAt[0] < 0) firstRepairAt[0] = now.get();
                store.replace(a, b);
            }
        };
        int repairs = TrustPersistence.watchdog(true, tracking, OWN, 500L, 100L, now::addAndGet, now::get, () -> true);
        assertTrue(repairs >= 1);
        assertEquals("First watchdog repair must happen before the first sleep", 0L, firstRepairAt[0]);
        assertEquals(2, ownedCount(store.disk, OWN));
        assertEquals(500L, now.get());
    }

    @Test public void watchdogKeepsRepairingLateShutdownWritesAndSwallowsErrors() throws Exception {
        byte[] clean = fixture(true, false);
        byte[] patched = new PackageTrust(clean).add(OWN);
        FakeStore store = new FakeStore(patched, clean);
        AtomicLong now = new AtomicLong(0);
        int[] ticks = {0};
        TrustPersistence.Sleeper shutdownChurn = millis -> {
            now.addAndGet(millis);
            ticks[0]++;
            // Package Manager's delayed settings write lands 400ms into shutdown, then errors on another read tick.
            if (now.get() == 400L) store.disk = store.pmsMemory.clone();
        };
        int repairs = TrustPersistence.watchdog(true, store, OWN, 1000L, 100L, shutdownChurn, now::get, () -> true);
        assertTrue(repairs >= 1);
        assertTrue(ticks[0] >= 9);
        assertEquals(2, ownedCount(store.disk, OWN));
    }

    @Test public void watchdogSurvivesStoreThrowingEveryPassWithoutStallingOrCrashing() throws Exception {
        byte[] clean = fixture(true, false);
        TrustPersistence.Store broken = new TrustPersistence.Store() {
            @Override public byte[] read() throws IOException { throw new IOException("transient io failure"); }
            @Override public void replace(byte[] a, byte[] b) throws IOException { throw new IOException("io failure"); }
        };
        AtomicLong now = new AtomicLong(0);
        int repairs = TrustPersistence.watchdog(true, broken, OWN, 300L, 50L, now::addAndGet, now::get, () -> true);
        assertEquals(0, repairs);
        assertTrue(now.get() >= 300L);
    }

    @Test public void watchdogFinalWriteLandsAfterPackageManagerDiesEvenIfItWritesOnItsDeathbed() throws Exception {
        byte[] clean = fixture(true, false);
        byte[] patched = new PackageTrust(clean).add(OWN);
        FakeStore store = new FakeStore(patched, clean);
        java.util.concurrent.atomic.AtomicBoolean alive = new java.util.concurrent.atomic.AtomicBoolean(true);
        int[] writesAfterDeath = {0};
        TrustPersistence.Store observing = new TrustPersistence.Store() {
            @Override public byte[] read() { return store.read(); }
            @Override public void replace(byte[] a, byte[] b) throws Exception {
                if (!alive.get()) writesAfterDeath[0]++;
                store.replace(a, b);
            }
        };
        int[] checks = {0};
        java.util.function.BooleanSupplier liveness = () -> {
            checks[0]++;
            if (checks[0] == 4) {
                // Package Manager flushes stale settings one last time as SIGTERM/SIGKILL takes it down.
                store.disk = store.pmsMemory.clone();
                alive.set(false);
            }
            return alive.get();
        };
        TrustPersistence.watchdog(true, observing, OWN, 5000L, 50L, millis -> {}, () -> 0L, liveness);
        assertEquals("Final repair must run after system_server was observed dead", 1, writesAfterDeath[0]);
        assertEquals(2, ownedCount(store.disk, OWN));
        assertEquals("Watchdog stops as soon as system_server is gone", 4, checks[0]);
    }

    @Test public void watchdogReturnsWithoutSleepingIfPackageManagerIsAlreadyGone() throws Exception {
        byte[] clean = fixture(true, false);
        FakeStore store = new FakeStore(clean, clean);
        int[] sleeps = {0};
        int repairs = TrustPersistence.watchdog(true, store, OWN, 5000L, 100L, millis -> { sleeps[0]++; }, () -> 0L, () -> false);
        assertEquals(1, repairs);
        assertEquals(0, sleeps[0]);
        assertEquals(2, ownedCount(store.disk, OWN));
    }

    @Test public void removalSettleAndWatchdogStopPackageManagerFromRestoringTrustInMemory() throws Exception {
        byte[] clean = fixture(true, false);
        byte[] withTrust = new PackageTrust(clean).add(OWN);
        FakeStore store = new FakeStore(withTrust, withTrust); // PMS memory still holds the trust.

        int[] sleeps = {0};
        TrustPersistence.Sleeper readdingPms = millis -> {
            sleeps[0]++;
            if (sleeps[0] == 2) store.disk = store.pmsMemory.clone(); // PMS rewrites pastSigs from memory.
        };
        TrustPersistence.settle(false, store, OWN, 4, 50L, readdingPms);
        assertEquals(0, ownedCount(store.disk, OWN));
        assertEquals(1, ownedCount(store.disk, FOREIGN));

        AtomicLong now = new AtomicLong(0);
        TrustPersistence.watchdog(false, store, OWN, 600L, 100L, (millis) -> {
            now.addAndGet(millis);
            if (now.get() == 200L) store.disk = store.pmsMemory.clone(); // late shutdown write restores pastSigs
        }, now::get, () -> true);
        assertEquals(0, ownedCount(store.disk, OWN));
        assertEquals(1, ownedCount(store.disk, FOREIGN));
    }

}
