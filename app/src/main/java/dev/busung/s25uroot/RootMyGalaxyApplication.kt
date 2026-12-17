package dev.busung.s25uroot

import android.app.Application
import android.content.Context
import android.os.UserManager
import rikka.shizuku.ShizukuProvider

/**
 * Turns on Shizuku's cross-process binder sharing, for every process this app runs in.
 *
 * The provider lives in the default process and nothing else shares its binder by default, so a
 * secondary process would look at Shizuku and see nothing running. The gate process is the
 * exception that waits: it must call startForeground before it asks this process for the binder,
 * because that call is what was still killing the app at unlock.
 *
 * The flag is per role rather than global on purpose. Only the provider's own process hosts the
 * binder, and asking a process that is not the host to share one would be asking it to do the
 * provider's job; the others ask for the binder the provider already has, at startup, because the
 * process can be created after Shizuku delivered it and the delivery broadcast has already been sent.
 */
class RootMyGalaxyApplication : Application() {
    private var isShizukuProviderProcess = false

    override fun attachBaseContext(base: Context) {
        super.attachBaseContext(base)
        val process = Application.getProcessName()
        if (process == base.packageName + AutoRootService.PROCESS_SUFFIX) {
            // Samsung turns an uncaught exception in this process into the clear-cache dialog.
            // The gate only exists to root after unlock, so it exits itself instead of reporting.
            Thread.setDefaultUncaughtExceptionHandler { thread, error ->
                android.util.Log.e("RootMyGalaxyBoot", "Uncaught in ${thread.name}", error)
                android.os.Process.killProcess(android.os.Process.myPid())
                kotlin.system.exitProcess(10)
            }
            // The flag is a field write. The binder request is not: it calls back into the
            // main process, and doing that before startForeground is what One UI kills.
            runCatching { ShizukuProvider.enableMultiProcessSupport(false) }
            return
        }
        if (process == base.packageName + EarlyRootService.PROCESS_SUFFIX) return

        isShizukuProviderProcess = process == base.packageName
        runCatching { ShizukuProvider.enableMultiProcessSupport(isShizukuProviderProcess) }
    }

    override fun onCreate() {
        super.onCreate()
        val process = Application.getProcessName()

        if (process == packageName + EarlyRootService.PROCESS_SUFFIX) {
            runCatching { AppLog.install(createDeviceProtectedStorageContext()) }
            return
        }
        // Nothing else in this process until the service has called startForeground.
        // A binder call or a throw here is the clear-cache dialog after unlock.
        if (process == packageName + AutoRootService.PROCESS_SUFFIX) return

        runCatching { AppLog.install(this) }

        if (isShizukuProviderProcess && getSystemService(UserManager::class.java).isUserUnlocked) {
            runCatching { EarlyRootStore.syncOptions(this) }
                .onFailure { AppLog.warn(AppLogTags.BOOT, "Boot options could not be updated: ${it.message}") }
        }

        runCatching { RunNotification.clearStale(this) }

        if (isShizukuProviderProcess) runCatching { SusfsAutoApps.watch(this) }

        if (!isShizukuProviderProcess) {
            runCatching { ShizukuProvider.requestBinderForNonProviderProcess(this) }
                .onFailure { AppLog.warn(AppLogTags.BOOT, "Shizuku binder request failed: ${it.message}") }
        }
    }
}
