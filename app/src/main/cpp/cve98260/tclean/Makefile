OBJCOPY ?= llvm-objcopy
obj-m += a17tclean.o

CFLAGS_a17tclean.o := -Os -Qn -fno-addrsig -fno-asynchronous-unwind-tables \
                      -fno-unwind-tables

all:
	$(MAKE) -C $(KDIR) M=$(CURDIR) \
		ARCH=arm64 \
		LLVM=1 \
		CONFIG_DEBUG_INFO_BTF_MODULES= \
		modules
	$(OBJCOPY) --strip-unneeded \
	           -R .comment -R .note.gnu.property \
	           -R .note.Linux -R .note.GNU-stack \
	           -R .BTF -R .BTF.base -R .llvm_addrsig \
	           -R .hyp.text -R .hyp.bss -R .hyp.rodata -R .hyp.event_ids \
	           -R .hyp.patchable_function_entries -R .hyp.data \
	           a17tclean.ko

clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) \
		ARCH=arm64 \
		LLVM=1 \
		clean
	rm -f a17tclean.lds

.PHONY: all clean
