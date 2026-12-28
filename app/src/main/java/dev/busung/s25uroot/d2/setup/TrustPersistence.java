package dev.busung.s25uroot.d2.setup;

import java.io.IOException;
import java.util.function.LongSupplier;

/**
 * Keeps a direct packages.xml signature-history edit on disk until Android restarts.
 * Package Manager holds signature settings in memory and rewrites packages.xml from that state on
 * its delayed settings timer, during package changes and while shutting down. These passes repair
 * the registry if such a write lands after our own edit and verify the disk state on every pass.
 * Pure Java with injected store/time hooks so the concurrency behavior is host-testable.
 */
final class TrustPersistence {
    interface Store {
        byte[] read() throws Exception;
        void replace(byte[] expectedOriginal, byte[] patched) throws Exception;
    }
    @FunctionalInterface interface Sleeper { void sleep(long millis) throws InterruptedException; }

    static final int SETTLE_ROUNDS = 4;
    static final long SETTLE_INTERVAL_MS = 200L;
    static final long WATCHDOG_INTERVAL_MS = 80L;

    private TrustPersistence() {}

    /** True when trust is on disk and survived a restart, so Package Manager loaded it at boot. */
    static boolean isActive(boolean trustedOnDisk, String preparedBootKey, String currentBootKey) {
        return trustedOnDisk && preparedBootKey != null && !preparedBootKey.isEmpty()
                && !preparedBootKey.equals("unknown") && currentBootKey != null
                && !preparedBootKey.equals(currentBootKey);
    }

    /** Returns true if a replacement write was needed. Throws if disk still lacks the trust afterward. */
    static boolean ensureAddedOnce(Store store, String key) throws Exception {
        byte[] current = store.read();
        PackageTrust trust = new PackageTrust(current);
        if (trust.ownedCount(key) != 0) return false;
        byte[] patched = trust.add(key);
        store.replace(current, patched);
        if (new PackageTrust(store.read()).ownedCount(key) == 0)
            throw new IOException("Package registry did not retain the helper certificate history");
        return true;
    }

    /** Returns true if a removal write was needed. Throws if owned trust remains on disk afterward. */
    static boolean ensureRemovedOnce(Store store, String owned) throws Exception {
        byte[] current = store.read();
        PackageTrust trust = new PackageTrust(current);
        if (trust.ownedCount(owned) == 0) return false;
        byte[] patched = trust.remove(owned);
        store.replace(current, patched);
        if (new PackageTrust(store.read()).ownedCount(owned) != 0)
            throw new IOException("Package registry retained removed certificate history");
        return true;
    }

    /**
     * Runs repair/verify passes separated by a short delay. A failed non-final pass is retried so a
     * concurrent Package Manager rename can resolve itself. The last pass runs immediately before
     * this method returns and must succeed (no sleep after it), or its failure is thrown.
     */
    static void settle(boolean add, Store store, String key, Sleeper sleeper) throws Exception {
        settle(add, store, key, SETTLE_ROUNDS, SETTLE_INTERVAL_MS, sleeper);
    }

    static void settle(boolean add, Store store, String key, int rounds, long intervalMillis, Sleeper sleeper) throws Exception {
        if (rounds < 1) throw new IllegalArgumentException("At least one settle pass is required");
        Exception lastError = null;
        for (int i = 0; i < rounds; i++) {
            try {
                if (add) ensureAddedOnce(store, key); else ensureRemovedOnce(store, key);
                lastError = null;
            } catch (Exception error) {
                lastError = error;
            }
            if (i < rounds - 1) sleepInterruptibly(sleeper, intervalMillis);
        }
        if (lastError != null) throw lastError;
    }

    /**
     * Guards packages.xml after native reboot was requested until system_server is confirmed dead.
     * Native init stops system_server with SIGTERM/SIGKILL on its shutdown schedule; once it is gone,
     * no Package Manager write can follow our final repair pass. Exits immediately after that final
     * verified write (or at maxDurationMillis as a safety cap) so /data is still mounted and our
     * result line is delivered to the caller before userspace teardown. Never throws.
     */
    static int watchdog(boolean add, Store store, String key, long maxDurationMillis, long intervalMillis,
                        Sleeper sleeper, LongSupplier clock, java.util.function.BooleanSupplier targetAlive) {
        long start = clock.getAsLong();
        long step = Math.max(1L, intervalMillis);
        int maxTicks = (int) (maxDurationMillis / step) + 4;
        int repairs = 0, ticks = 0;
        while (true) {
            boolean alive = safeAlive(targetAlive);
            if (!alive) {
                if (runPass(add, store, key)) repairs++;
                return repairs; // Final write lands after Package Manager's last possible write.
            }
            if (runPass(add, store, key)) repairs++;
            long elapsed = clock.getAsLong() - start;
            ticks++;
            if (elapsed >= maxDurationMillis || ticks >= maxTicks) {
                if (runPass(add, store, key)) repairs++;
                return repairs;
            }
            long remaining = maxDurationMillis - elapsed;
            try {
                sleeper.sleep(Math.min(step, remaining));
            } catch (InterruptedException interrupted) {
                Thread.currentThread().interrupt();
                return repairs;
            }
        }
    }

    private static boolean runPass(boolean add, TrustPersistence.Store store, String key) {
        try {
            return add ? ensureAddedOnce(store, key) : ensureRemovedOnce(store, key);
        } catch (Exception ignored) {
            return false; // Raced or shutdown-unmount failure; keep guarding until the next pass.
        }
    }

    private static boolean safeAlive(java.util.function.BooleanSupplier targetAlive) {
        try {
            return targetAlive.getAsBoolean();
        } catch (Exception ignored) {
            return true; // Fail closed toward guarding longer until the time cap rather than exiting early.
        }
    }

    private static void sleepInterruptibly(Sleeper sleeper, long millis) throws InterruptedException {
        try {
            sleeper.sleep(millis);
        } catch (InterruptedException interrupted) {
            Thread.currentThread().interrupt();
            throw interrupted;
        }
    }
}
