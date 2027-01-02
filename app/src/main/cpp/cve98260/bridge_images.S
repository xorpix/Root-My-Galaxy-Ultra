/* RMGU's rebuilt android13-5.15 DFRoot bridges for the five supported flavors,
 * embedded unchanged. Built with -I pointing at app/src/main/cpp/cve98260. */

.section .rodata

.balign 16
.global bridge_kernelsu_start
.global bridge_kernelsu_end
bridge_kernelsu_start:
    .incbin "bridge/dirtyfrag-android13-5.15-kernelsu.ko"
bridge_kernelsu_end:

.balign 16
.global bridge_kernelsu_next_start
.global bridge_kernelsu_next_end
bridge_kernelsu_next_start:
    .incbin "bridge/dirtyfrag-android13-5.15-kernelsu-next.ko"
bridge_kernelsu_next_end:

.balign 16
.global bridge_resukisu_start
.global bridge_resukisu_end
bridge_resukisu_start:
    .incbin "bridge/dirtyfrag-android13-5.15-resukisu.ko"
bridge_resukisu_end:

.balign 16
.global bridge_kowsu_start
.global bridge_kowsu_end
bridge_kowsu_start:
    .incbin "bridge/dirtyfrag-android13-5.15-kowsu.ko"
bridge_kowsu_end:

.balign 16
.global bridge_sukisu_start
.global bridge_sukisu_end
bridge_sukisu_start:
    .incbin "bridge/dirtyfrag-android13-5.15-sukisu.ko"
bridge_sukisu_end:

.balign 16
.global tclean_start
.global tclean_end
tclean_start:
    .incbin "bridge/a17tclean.ko"
tclean_end:

.section .note.GNU-stack,"",%progbits
