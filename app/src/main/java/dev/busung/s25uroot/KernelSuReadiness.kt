package dev.busung.s25uroot

/** Which mount namespace the module mounts were counted in. */
internal enum class MountNamespace {
    /** The shell is already in init's namespace, so counting here counts the right thing. */
    Same,

    /** Init's namespace differs and was entered to do the count. */
    Entered,

    /** Init's namespace differs and could not be entered, so the count is unknown. */
    Unavailable,
}

/**
 * What a post-root probe found about the modules a restart would pick up.
 *
 * [expected] is what the module directories say should be mounted - every enabled module whose
 * `system` overlay actually holds files - and [mounted] is how many of those modules have an overlay
 * mount visible. Both count modules rather than mountinfo lines, and an enabled module that cannot be
 * mounted (or was skipped) is one a Zygote restart cannot load from mounts.
 */
internal data class ModuleMountState(
    val bootToken: String,
    val uidZero: Boolean,
    val namespace: MountNamespace,
    val expected: Int,
    val mounted: Int,
) {
    /** Whether every module that should be mounted is, as far as this probe could tell. */
    val mountsComplete: Boolean
        get() = when {
            expected == 0 -> true
            namespace == MountNamespace.Unavailable -> false
            else -> mounted >= expected
        }

    /** Whether anything was positively found missing, as opposed to not being checkable. */
    val definitelyMissingMounts: Boolean
        get() = namespace != MountNamespace.Unavailable && expected > 0 && mounted < expected
}

/**
 * Reads KernelSU's module mounts from init's mount namespace.
 *
 * Control being reachable is not the same as the module mounts being in place, and the two are
 * deliberately separate contracts: a run needs control, while anything that repairs or reloads
 * modules has to check its own mount result. That check cannot be made from wherever the command
 * happens to run, because module mounts are per-mount-namespace - the same reason a userspace
 * transition has to be asked of init rather than done from here. So the probe compares init's
 * namespace with its own, and enters init's when they differ, using `nsenter` if the device has it.
 *
 * The count comes from the modules themselves rather than from a list kept here: a module is expected
 * to be mounted when it is enabled and carries a `system` overlay, so installing or disabling one
 * changes the expectation without this app having to know which modules exist.
 */
internal object KernelSuReadiness {

    /** The single line the shell prints, e.g. `boot=… uid=0 ns=entered want=2 got=2`. */
    internal const val REPORT_PREFIX = "RMG_MODULE_MOUNTS"

    /**
     * Sets `rmg_want` and space-separated `rmg_modules` to the enabled modules that actually carry
     * files or symlinks inside `system/` (or `skip_mount`-free overlays). An empty `system/` directory
     * mounts nothing, so expecting a mount from it only produces false "not mounted" refusals.
     */
    internal fun expectedModulesScript(moduleRoot: String): String = """
        rmg_want=0
        rmg_modules=''
        for rmg_module in ${shellQuote(moduleRoot)}/*/; do
            [ -e "${'$'}rmg_module/disable" ] && continue
            [ -e "${'$'}rmg_module/remove" ] && continue
            [ -e "${'$'}rmg_module/skip_mount" ] && continue
            [ -d "${'$'}rmg_module/system" ] || continue
            rmg_first=$(find "${'$'}rmg_module/system" -type f 2>/dev/null | head -n 1)
            [ -n "${'$'}rmg_first" ] || rmg_first=$(find "${'$'}rmg_module/system" -type l 2>/dev/null | head -n 1)
            [ -n "${'$'}rmg_first" ] || continue
            rmg_dir="${'$'}{rmg_module%/}"
            rmg_id="${'$'}{rmg_dir##*/}"
            rmg_modules="${'$'}rmg_modules ${'$'}rmg_id"
            rmg_want=${'$'}((rmg_want + 1))
        done
    """.trimIndent()

    /**
     * Counts, into `rmg_mc` (also printed), how many ids in `rmg_modules` have at least one mount of
     * their `system` overlay in `mountinfoPath`, in the mount namespace this shell belongs to.
     *
     * Mountinfo never carries a bind source as an absolute VFS path: its `root` field is relative to
     * the backing filesystem root and its source field is the superblock device or `tmpfs`/`overlay`.
     * A bind of `/data/adb/modules/<id>/system/...` therefore shows `root` as `/adb/modules/<id>/...`,
     * `/modules/<id>/...` or `/<id>/...` depending on which directory is a mount point, never literally
     * `/data/adb/modules/...`. Grepping the whole file for `/data/adb/modules` missed every magic-mount
     * bind mount and counted only overlayfs `lowerdir` lines or mounts on the module storage itself.
     * Checking each module's `<id>/system` against `root` (or overlay `lowerdir`) and ignoring mount
     * points under `/data/adb` counts each module once rather than counting its files' bind mounts.
     */
    internal fun mountedCountScript(mountinfoPath: String): String = """
        rmg_mc=0
        for rmg_id in ${'$'}rmg_modules; do
            if grep -F "/${'$'}rmg_id/system" ${shellQuote(mountinfoPath)} 2>/dev/null | while IFS= read -r rmg_l; do
                set -- ${'$'}rmg_l
                case "${'$'}5" in /data/adb/*) continue ;; esac
                case "${'$'}4" in */"${'$'}rmg_id"/system*) echo yes; break ;; esac
                case "${'$'}rmg_l" in *lowerdir=*"/${'$'}rmg_id/system"*) echo yes; break ;; esac
            done | grep -q yes; then
                rmg_mc=${'$'}((rmg_mc + 1))
            fi
        done
        printf '%s' "${'$'}rmg_mc"
    """.trimIndent()

    private fun countFunction(mountinfoPath: String): String =
        "rmg_count_mounted() {\n" + mountedCountScript(mountinfoPath) + "\n}"

    /** Host-testable probe over [moduleRoot] and [mountinfoPath] without namespace entry. */
    internal fun localProbeScript(moduleRoot: String, mountinfoPath: String): String =
        expectedModulesScript(moduleRoot) + "\n" + countFunction(mountinfoPath) + "\n" + """
        rmg_got=$(rmg_count_mounted)
        printf 'want=%s got=%s\n' "${'$'}rmg_want" "${'$'}rmg_got"
        """.trimIndent() + "\n"

    /**
     * The shared half: sets `rmg_boot`, `rmg_uid`, `rmg_ns`, `rmg_want` and `rmg_got`.
     *
     * Shared with the scripts that repair modules rather than written twice, because "what counts as
     * a module that should be mounted" is one rule, and two copies of it would be two rules the day
     * one of them changed. `want` and `got` both count modules (not mountinfo lines), so `got >= want`
     * means every module expected to be mounted has a mount visible.
     */
    internal fun variables(): String {
        val fnDef = countFunction("/proc/self/mountinfo")
        val nsScript = fnDef + "\nrmg_modules=\"${'$'}1\"\nrmg_count_mounted\n"
        return expectedModulesScript("/data/adb/modules") + "\n" + """
        rmg_boot=$(cat /proc/sys/kernel/random/boot_id 2>/dev/null)
        rmg_uid=$(id -u 2>/dev/null)
        rmg_init_ns=$(readlink /proc/1/ns/mnt 2>/dev/null)
        rmg_self_ns=$(readlink /proc/self/ns/mnt 2>/dev/null)
        $fnDef
        if [ "${'$'}rmg_init_ns" = "${'$'}rmg_self_ns" ]; then
            rmg_ns=same
            rmg_got=$(rmg_count_mounted)
        elif command -v nsenter >/dev/null 2>&1 && nsenter -t 1 -m -- true 2>/dev/null; then
            rmg_ns=entered
            rmg_got=$(nsenter -t 1 -m -- /system/bin/sh -c ${shellQuote(nsScript)} -- "${'$'}rmg_modules" 2>/dev/null)
        else
            rmg_ns=unavailable
            rmg_got=-1
        fi
        case "${'$'}rmg_got" in ''|*[!0-9]*) rmg_ns=unavailable; rmg_got=-1 ;; esac
        """.trimIndent()
    }

    internal fun command(): String = variables() + "\n" + """
        printf '%s boot=%s uid=%s ns=%s want=%s got=%s\n' \
            '$REPORT_PREFIX' "${'$'}rmg_boot" "${'$'}rmg_uid" "${'$'}rmg_ns" "${'$'}rmg_want" "${'$'}rmg_got"
    """.trimIndent() + "\n"

    /**
     * The same reading, as a condition a script can refuse on: true when nothing was found missing.
     *
     * An unreadable namespace passes rather than fails, exactly as it does app-side - a script that
     * refused whenever its check could not run would refuse on every device without `nsenter`.
     */
    internal fun mountsPresentCondition(): String =
        "[ \"${'$'}rmg_ns\" = unavailable ] || [ \"${'$'}rmg_got\" -ge \"${'$'}rmg_want\" ]"

    /**
     * The probe's own report, or null when it did not print one.
     *
     * Null and "found nothing mounted" are kept apart on purpose: a device where the probe never ran
     * is not a device that is missing its modules.
     */
    internal fun parse(output: String): ModuleMountState? {
        val line = output.lineSequence().map(String::trim).firstOrNull { it.startsWith(REPORT_PREFIX) }
            ?: return null
        val fields = line.substringAfter(REPORT_PREFIX).trim()
            .split(' ')
            .mapNotNull { field ->
                val separator = field.indexOf('=')
                if (separator <= 0) null else field.take(separator) to field.substring(separator + 1)
            }
            .toMap()
        val namespace = when (fields["ns"]) {
            "same" -> MountNamespace.Same
            "entered" -> MountNamespace.Entered
            "unavailable" -> MountNamespace.Unavailable
            else -> return null
        }
        return ModuleMountState(
            bootToken = fields["boot"].orEmpty(),
            uidZero = fields["uid"] == "0",
            namespace = namespace,
            expected = fields["want"]?.toIntOrNull() ?: return null,
            mounted = fields["got"]?.toIntOrNull() ?: return null,
        )
    }

    /**
     * Asks the device, through [shell], which is expected to be a root shell.
     *
     * Best-effort like the rest of the post-root probes: a probe that cannot run reports nothing
     * rather than throwing, because what it is measuring is a condition, not the command's success.
     */
    internal fun probe(shell: (String) -> ShizukuController.ShellResult): ModuleMountState? =
        runCatching { parse(shell(command()).output) }.getOrNull()

    /**
     * Why a module repair must not go ahead, or null when it may.
     *
     * Only a positive finding refuses the action. An unreadable namespace or an unreadable report says
     * the mounts could not be checked, and an action that is refused whenever a check is unavailable
     * would be unusable on the devices that cannot make it - so those are reported and allowed.
     */
    internal fun refusal(state: ModuleMountState?, expectedBootToken: String): String? = when {
        state == null -> null
        !state.uidZero -> "the module mounts could not be read as root"
        state.bootToken != expectedBootToken ->
            "the device rebooted while the module mounts were being read"
        state.definitelyMissingMounts ->
            "only ${state.mounted} of ${state.expected} enabled modules are mounted, so restarting " +
                "Zygote now would not load them"
        else -> null
    }
}
