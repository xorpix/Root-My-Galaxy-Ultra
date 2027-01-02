/* RMGU's existing android16-6.12 DFRoot bridges, embedded unchanged.
 * The build passes app/src/main/cpp/dirtyfrag as an assembler include path.
 * No backend driver or UAPI source is duplicated here. */

.section .rodata

.macro RMGU_KO symbol, filename
    .balign 16
    .global \symbol\()_start
    .global \symbol\()_end
\symbol\()_start:
    .incbin "\filename"
\symbol\()_end:
.endm

RMGU_KO rmgu_ko_kernelsu, "ko/dirtyfrag-android16-6.12-kernelsu.ko"
RMGU_KO rmgu_ko_kernelsu_next, "ko/dirtyfrag-android16-6.12-kernelsu-next.ko"
RMGU_KO rmgu_ko_resukisu, "ko/dirtyfrag-android16-6.12-resukisu.ko"
RMGU_KO rmgu_ko_kowsu, "ko/dirtyfrag-android16-6.12-kowsu.ko"
RMGU_KO rmgu_ko_sukisu, "ko/dirtyfrag-android16-6.12-sukisu.ko"
RMGU_KO rmgu_ko_kernelsu_66, "ko/dirtyfrag-android15-6.6-kernelsu.ko"

.section .note.GNU-stack,"",%progbits
