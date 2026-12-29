/* RMGU's rebuilt android13-5.15 KernelSU DFRoot bridge, embedded unchanged.
 * Built with -I pointing at app/src/main/cpp/cve98260. */

.section .rodata

.balign 16
.global bridge_kernelsu_start
.global bridge_kernelsu_end
bridge_kernelsu_start:
    .incbin "bridge/dirtyfrag-android13-5.15-kernelsu.ko"
bridge_kernelsu_end:

.section .note.GNU-stack,"",%progbits
