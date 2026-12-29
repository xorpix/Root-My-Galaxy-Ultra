/*
 * Single static executable entry point for RMGU's CVE-2026-98260 build.
 *
 * Upstream used launcher + libmagicroot.so so a loader-free child could run
 * before dlopen. This binary is fully static: the "wait" child calls our
 * bridge loader directly with no dynamic linker at all.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int cve98260_main(int argc, char **argv);
int rmgu_bridge_wait(void);

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);

    if (argc > 1 && argv[1] && strcmp(argv[1], "wait") == 0) {
        const char *mode = getenv("CVE_KSU_MODE");
        if (mode && strcmp(mode, "1") == 0)
            return rmgu_bridge_wait();
        _exit(93);
    }
    if (argc > 1 && argv[1] &&
        (!strcmp(argv[1], "ksugrant") || !strcmp(argv[1], "shell")))
        _exit(94);

    return cve98260_main(argc, argv);
}
