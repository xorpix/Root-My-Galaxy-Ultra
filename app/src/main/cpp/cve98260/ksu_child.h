/*
 * Wire format shared by the exploit library and the launcher.
 *
 * The exec'd child normally dlopens libmagicroot.so and runs
 * cve98260_wait().  The launcher also implements the KernelSU wait path
 * itself, so it can finish a module load without dlopen when the re-exec'd
 * root process is not allowed to map the library.
 *
 * Since 1.5.4 the exec thread opens the patched module and copies it into a
 * memfd before execve(), then hands both descriptors to the child.  Since
 * 1.5.7 the child tries init_module() from the memfd image first and uses
 * finit_module() on the inherited descriptor only as a fallback.  Both
 * descriptors were created with the pre-plant shell creds, so a post-plant
 * file hook (Samsung Defex PED, immutable, DTM) cannot deny the read.  The
 * report says which stage produced an error so a rejection names its step.
 */
#ifndef CVE98260_KSU_CHILD_H
#define CVE98260_KSU_CHILD_H

#define CHILD_HELLO 0x52445931
#define CHILD_MAGIC 0x50474552

/* report.stage values */
#define CHILD_STAGE_NONE   0 /* no descriptor was obtained */
#define CHILD_STAGE_FD     1 /* descriptor inherited from the exec thread */
#define CHILD_STAGE_OPEN   2 /* child opened CVE_KSU_PATCHED itself */
#define CHILD_STAGE_FINIT  3 /* finit_module fallback attempted; see ksu_ret */
#define CHILD_STAGE_INIT   4 /* init_module from the memfd attempted first; see init_ret */

struct child_report {
    int magic;
    int stage;
    int uid, euid;
    int ruid, reuid, rsuid;
    int setuid_ret, setuid_errno;
    int ksu_ret, ksu_errno;    /* finit_module result */
    int init_ret, init_errno;  /* init_module fallback result */
    int open_errno;            /* EPERM/EACCES from open or fd validation */
    int probe_errno;           /* errno from a 16-byte pread() at offset 0 */
    int ko_fd;                 /* path descriptor used for finit_module */
    int ko_mode;               /* fstat st_mode of ko_fd */
    int ko_memfd;              /* memfd holding the patched image */
    int _pad;
    unsigned long long ko_size;
    unsigned long long ko_memfd_size;
    unsigned long long cap_effective;
};

#endif
