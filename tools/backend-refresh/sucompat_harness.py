#!/usr/bin/env python3
"""Exercise actual Samsung fallback C source on a Linux build host.

Kernel registration and entry are harness boundaries; production guards, wrappers,
registration and unwind run unchanged. This is not a live kernel qualification.
"""
import argparse
from pathlib import Path
import subprocess
import tempfile

PRELUDE = r'''
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <stdint.h>
#define __nocfi
#define unlikely(x) (x)
#define READ_ONCE(x) (x)
#define pr_info(...) ((void)0)
#define __NR_execve 221
#define __NR_execveat 281
#define __NR_newfstatat 79
#define __NR_faccessat 48
#define __NR_statx 291
#define __NR_faccessat2 439
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); exit(1); } } while (0)
struct pt_regs { int syscallno; unsigned long ip; };
typedef unsigned char kprobe_opcode_t;
struct kprobe { int (*pre_handler)(struct kprobe *, struct pt_regs *); kprobe_opcode_t *addr; };
static struct pt_regs task_regs;
static void *current;
static struct pt_regs *task_pt_regs(void *p) { (void)p; return &task_regs; }
static struct { unsigned val; } current_uid(void) { return (typeof(current_uid())){10123}; }
static bool allow_uid = true, ksu_su_compat_enabled = true;
static bool ksu_is_allow_uid_for_current(unsigned uid) { CHECK(uid == 10123); return allow_uid; }
static void instruction_pointer_set(struct pt_regs *r, unsigned long ip) { r->ip = ip; }
static uintptr_t table[512];
static uintptr_t *ksu_syscall_table = table;
static struct kprobe *active[8];
static int active_count, attempt, fail_at, feature_init, feature_exit, handler_nr;
static int probe_nr(struct kprobe *p) { return (int)(uintptr_t)p->addr - 1; }
static int register_kprobe(struct kprobe *p) {
    if (++attempt == fail_at) return -EIO;
    CHECK(active_count < 8); active[active_count++] = p; return 0;
}
static void unregister_kprobe(struct kprobe *p) {
    CHECK(active_count > 0); CHECK(active[active_count - 1] == p); --active_count;
}
static void ksu_sucompat_init(void) { ++feature_init; }
static void ksu_sucompat_exit(void) { ++feature_exit; }
static long inner_hook(int nr, const struct pt_regs *regs) {
    CHECK(regs == &task_regs); CHECK(task_regs.syscallno == -2); handler_nr = nr;
    /* Both exec paths execute the opened daemon through original execveat. */
    int original = (nr == 221 || nr == 281) ? 281 : nr;
    for (int i = 0; i < active_count; ++i) if (probe_nr(active[i]) == original) {
        struct pt_regs entry = { .ip = 123 };
        CHECK(active[i]->pre_handler(active[i], &entry) == 0);
        CHECK(entry.ip == 123); CHECK(task_regs.syscallno == original);
    }
    return -ENOENT; /* Return is propagated; no fatal negative control. */
}
static long ksu_hook_execve(int nr, const struct pt_regs *r) {
    CHECK(nr == __NR_execve); return inner_hook(nr, r);
}
static long ksu_hook_execveat(int nr, const struct pt_regs *r) {
    CHECK(nr == __NR_execveat); return inner_hook(nr, r);
}
static long ksu_hook_newfstatat(int nr, const struct pt_regs *r) {
    CHECK(nr == __NR_newfstatat || nr == __NR_statx); return inner_hook(nr, r);
}
static long ksu_hook_faccessat(int nr, const struct pt_regs *r) {
    CHECK(nr == __NR_faccessat || nr == __NR_faccessat2); return inner_hook(nr, r);
}
'''

TESTS = r'''
static void reset(void) {
    CHECK(active_count == 0);
    attempt = feature_init = feature_exit = 0;
    fail_at = -1;
    allow_uid = ksu_su_compat_enabled = true;
    for (int i = 0; i < 512; ++i) table[i] = (uintptr_t)i + 1;
}
int main(void) {
    const int expected[] = {221, 281, 79, 48, 291, 439};
    reset();
    CHECK(samsung_sucompat_hook_init() == 0);
    CHECK(active_count == 6);
    CHECK(feature_init == 1 && feature_exit == 0);
    for (int i = 0; i < 6; ++i) {
        struct kprobe *p = active[i];
        CHECK(probe_nr(p) == expected[i]);
        struct pt_regs entry = { .ip = 123 };
        task_regs.syscallno = expected[i];
        allow_uid = false;
        CHECK(p->pre_handler(p, &entry) == 0 && entry.ip == 123);
        CHECK(task_regs.syscallno == expected[i]);
        allow_uid = true; ksu_su_compat_enabled = false;
        CHECK(p->pre_handler(p, &entry) == 0 && entry.ip == 123);
        CHECK(task_regs.syscallno == expected[i]);
        ksu_su_compat_enabled = true;
        task_regs.syscallno = -2;
        CHECK(p->pre_handler(p, &entry) == 0 && entry.ip == 123);
        CHECK(task_regs.syscallno == expected[i]);
        CHECK(p->pre_handler(p, &entry) == 1 && entry.ip != 123);
        long (*wrapper)(const struct pt_regs *) = (void *)entry.ip;
        CHECK(wrapper(&task_regs) == -ENOENT);
        CHECK(handler_nr == expected[i]);
        CHECK(task_regs.syscallno == expected[i]);
    }
    samsung_sucompat_hook_exit();
    CHECK(active_count == 0 && feature_exit == 1);
    samsung_sucompat_hook_exit();
    CHECK(feature_exit == 1);
    for (int fail = 1; fail <= 6; ++fail) {
        reset(); fail_at = fail;
        CHECK(samsung_sucompat_hook_init() == -EIO);
        CHECK(active_count == 0 && attempt == fail);
        CHECK(!samsung_sucompat_kprobes_registered);
        CHECK(feature_init == 1 && feature_exit == 1);
        samsung_sucompat_hook_exit(); CHECK(feature_exit == 1);
    }
    reset(); ksu_syscall_table = NULL;
    CHECK(samsung_sucompat_hook_init() == -ENOENT);
    CHECK(attempt == 0 && feature_init == 0 && feature_exit == 0);
    puts("PASS: six syscall hooks, grant/feature guards, reentry, restoration, six unwind failures, teardown");
    return 0;
}
'''


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("source", type=Path)
    args = parser.parse_args()
    if Path("/system/bin/getprop").exists():
        raise SystemExit("Refusing native test execution on the live Android phone; use the PC")
    source = args.source.read_text()
    start = source.index("static bool samsung_sucompat_kprobes_registered;")
    end = source.index("static void setresuid_task_work_func", start)
    with tempfile.TemporaryDirectory(prefix="ksu-execveat-test-") as work:
        cfile, binary = Path(work) / "test.c", Path(work) / "test"
        cfile.write_text(PRELUDE + source[start:end] + TESTS)
        subprocess.run(["cc", "-std=gnu11", "-Wall", "-Wextra", "-Wno-unused-parameter",
                        "-Wno-unused-function", "-Werror", str(cfile), "-o", str(binary)], check=True)
        return subprocess.run([str(binary)], check=False, timeout=10).returncode


if __name__ == "__main__":
    raise SystemExit(main())
