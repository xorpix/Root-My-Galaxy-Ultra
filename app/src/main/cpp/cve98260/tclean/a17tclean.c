/*
 * A17-only cleanup of leftover zombie POSIX per-task CPU timerqueue roots after
 * a CVE-2026-98260 timer-plant run (issue #108).
 *
 * Root cause of the post-root reboot panic on SM-A176B / A176BXXS9DZL2:
 * failed plants (and burst-hit plants whose pages were reallocated) leave freed
 * k_itimer nodes linked in a zombie task's task->posix_cputimers bases[].tqhead
 * rbtree (posix_cpu_timer_del WARN path skipped timerqueue_del before RCU free).
 * While nobody reaps the zombie, nothing walks that rbtree. On a normal Android
 * reboot, init's shutdown kills untracked holder processes with SIGKILL after
 * SIGTERM grace and then reaps them and reparented zombies; release_task() ->
 * __exit_signal() -> posix_cpu_timers_exit() calls timerqueue_del()/rb_erase() on
 * reallocated rb_node memory and panics the kernel (PC rb_erase / rb_next, LR
 * timerqueue_del, confirmed in SysDump last_kmsg).
 *
 * DZL2 disassembly proof of what must be empty for a no-op reap:
 *   posix_cpu_timers_exit @ 0xffffffc0081bb824:
 *     ldr x20, [x0, #0x748]; cbz x20 -> skips bases[0] loop
 *     ldr x20, [x19, #0x760]; cbz x20 -> skips bases[1] loop
 *     ldr x20, [x19, #0x778]; cbz x20 -> skips bases[2] loop (ret)
 *   posix_cpu_timers_exit_group @ 0xffffffc0081bb8bc:
 *     checks signal posix_cputimers leftmost at signal+0x128, +0x140, +0x158.
 * Emptying rb_root.rb_node, rb_leftmost and restoring nextevt = U64_MAX and
 * timers_active/expiry_active = 0 matches posix_cputimers_init() (linux/posix-timers.h).
 * All offsets below come from exact DZL2 BTF (btf.raw):
 *   task_struct.tasks=0x4d0, thread_group=0x688, exit_state=0x56c, signal=0x7f0,
 *   posix_cputimers=0x738; struct posix_cputimer_base { u64 nextevt; tqhead } size 24,
 *   tqhead at +8 (rb_root.rb_root.rb_node at +0, rb_root.rb_leftmost at +8),
 *   posix_cputimers.timers_active=+0x48, expiry_active=+0x4c; signal posix_cputimers=0x118.
 * Only tasks with exit_state != 0 (zombies/dead tasks, skipped by run_posix_cpu_timers
 * which cbz-checks exit_state) are touched, under write_lock(&tasklist_lock) which
 * excludes release_task() and reparenting. No code patching, no kprobes, no writes
 * to live tasks or to signal queues of groups that still have live threads.
 */
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/rwlock.h>
#include <linux/sched.h>
#include <linux/types.h>

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("A17 CVE-2026-98260 zombie CPU timerqueue head cleanup");

extern rwlock_t tasklist_lock;

#define TASK_OFF_TASKS          0x4d0UL
#define TASK_OFF_THREAD_GROUP   0x688UL
#define TASK_OFF_EXIT_STATE     0x56cUL
#define TASK_OFF_SIGNAL         0x7f0UL
#define TASK_OFF_PCT            0x738UL
#define SIG_OFF_PCT             0x118UL

#define PCT_BASE_STRIDE         0x18UL
#define BASE_OFF_NEXTEVT        0x00UL
#define BASE_OFF_RB_ROOT        0x08UL
#define BASE_OFF_RB_LEFTMOST    0x10UL
#define PCT_OFF_TIMERS_ACTIVE   0x48UL
#define PCT_OFF_EXPIRY_ACTIVE   0x4cUL

#define MAX_LIST_STEPS          262144

struct clean_stats {
    int tasks;
    int task_bases;
    int groups;
    int group_bases;
};

static int cleaned_tasks;
static int cleaned_bases;
static int cleaned_groups;
static int remaining_dirty;

module_param(cleaned_tasks, int, 0444);
module_param(cleaned_bases, int, 0444);
module_param(cleaned_groups, int, 0444);
module_param(remaining_dirty, int, 0444);

static bool kptr_ok(unsigned long p)
{
    return (p >> 56) == 0xffUL && (p & 7UL) == 0;
}

static int pct_dirty_bases(unsigned char *pct)
{
    int dirty = 0, b;

    for (b = 0; b < 3; b++) {
        unsigned char *base = pct + b * PCT_BASE_STRIDE;
        unsigned long root = READ_ONCE(*(volatile unsigned long *)(base + BASE_OFF_RB_ROOT));
        unsigned long left = READ_ONCE(*(volatile unsigned long *)(base + BASE_OFF_RB_LEFTMOST));

        if (root || left)
            dirty++;
    }
    return dirty;
}

static void pct_reset(unsigned char *pct)
{
    int b;

    for (b = 0; b < 3; b++) {
        unsigned char *base = pct + b * PCT_BASE_STRIDE;

        WRITE_ONCE(*(unsigned long *)(base + BASE_OFF_RB_ROOT), 0UL);
        WRITE_ONCE(*(unsigned long *)(base + BASE_OFF_RB_LEFTMOST), 0UL);
        WRITE_ONCE(*(unsigned long *)(base + BASE_OFF_NEXTEVT), ~0UL);
    }
    WRITE_ONCE(*(unsigned int *)(pct + PCT_OFF_TIMERS_ACTIVE), 0U);
    WRITE_ONCE(*(unsigned int *)(pct + PCT_OFF_EXPIRY_ACTIVE), 0U);
}

static void visit_task(unsigned char *t_tb, int clean, int *live_threads, struct clean_stats *st)
{
    int d;

    if (READ_ONCE(*(volatile unsigned int *)(t_tb + TASK_OFF_EXIT_STATE)) == 0) {
        (*live_threads)++;
        return;
    }
    d = pct_dirty_bases(t_tb + TASK_OFF_PCT);
    if (d > 0) {
        if (clean)
            pct_reset(t_tb + TASK_OFF_PCT);
        st->tasks++;
        st->task_bases += d;
    }
}

static int walk_tasks(int clean, struct clean_stats *st)
{
    unsigned char *init_tb = (unsigned char *)&init_task;
    unsigned long head_node = (unsigned long)(init_tb + TASK_OFF_TASKS);
    unsigned long cur_node = READ_ONCE(*(volatile unsigned long *)head_node);
    int steps = 0;

    while (cur_node != head_node) {
        unsigned char *p_tb;
        unsigned long pg_head, pg_cur;
        int live_threads = 0, gsteps = 0;

        if (!kptr_ok(cur_node) || ++steps > MAX_LIST_STEPS)
            return -EFAULT;
        p_tb = (unsigned char *)(cur_node - TASK_OFF_TASKS);
        if (!kptr_ok((unsigned long)p_tb))
            return -EFAULT;

        visit_task(p_tb, clean, &live_threads, st);

        pg_head = (unsigned long)(p_tb + TASK_OFF_THREAD_GROUP);
        pg_cur = READ_ONCE(*(volatile unsigned long *)pg_head);
        while (pg_cur != pg_head) {
            unsigned char *t_tb;

            if (!kptr_ok(pg_cur) || ++gsteps > MAX_LIST_STEPS)
                return -EFAULT;
            t_tb = (unsigned char *)(pg_cur - TASK_OFF_THREAD_GROUP);
            if (!kptr_ok((unsigned long)t_tb))
                return -EFAULT;
            if (t_tb != p_tb)
                visit_task(t_tb, clean, &live_threads, st);
            pg_cur = READ_ONCE(*(volatile unsigned long *)pg_cur);
        }

        if (live_threads == 0) {
            unsigned long sig = READ_ONCE(*(volatile unsigned long *)(p_tb + TASK_OFF_SIGNAL));
            int gd;

            if (sig && kptr_ok(sig)) {
                gd = pct_dirty_bases((unsigned char *)sig + SIG_OFF_PCT);
                if (gd > 0) {
                    if (clean)
                        pct_reset((unsigned char *)sig + SIG_OFF_PCT);
                    st->groups++;
                    st->group_bases += gd;
                }
            }
        }

        cur_node = READ_ONCE(*(volatile unsigned long *)(p_tb + TASK_OFF_TASKS));
    }
    return 0;
}

static int __init a17tclean_init(void)
{
    struct clean_stats s1, s2;
    int rc;

    memset(&s1, 0, sizeof(s1));
    memset(&s2, 0, sizeof(s2));

    write_lock(&tasklist_lock);
    rc = walk_tasks(1, &s1);
    if (!rc)
        rc = walk_tasks(0, &s2);
    write_unlock(&tasklist_lock);

    if (rc) {
        pr_err("a17tclean: task list walk failed rc=%d; refusing module load\n", rc);
        return rc;
    }
    if (s2.task_bases != 0 || s2.group_bases != 0) {
        pr_err("a17tclean: residual dirty bases task=%d group=%d; refusing module load\n",
               s2.task_bases, s2.group_bases);
        return -EIO;
    }

    cleaned_tasks = s1.tasks;
    cleaned_bases = s1.task_bases + s1.group_bases;
    cleaned_groups = s1.groups;
    remaining_dirty = s2.task_bases + s2.group_bases;
    pr_info("a17tclean: clean OK tasks=%d bases=%d groups=%d remaining=%d\n",
            cleaned_tasks, cleaned_bases, cleaned_groups, remaining_dirty);
    return 0;
}

static void __exit a17tclean_exit(void)
{
    pr_info("a17tclean: exit\n");
}

module_init(a17tclean_init);
module_exit(a17tclean_exit);
