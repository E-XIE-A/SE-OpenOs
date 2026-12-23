CLANG ?= clang
LD_LLD ?= ld.lld
VERSION := $(shell cat ../VERSION)
TARGET = --target=aarch64-none-elf
CFLAGS = $(TARGET) -std=gnu11 -ffreestanding -fno-builtin -fstack-protector-strong -mstack-protector-guard=global -fno-pic \
  -fno-omit-frame-pointer -mgeneral-regs-only -mstrict-align -O2 -Wall -Wextra -Werror \
  -DOPENOS_VERSION=\"$(VERSION)\"
ASFLAGS = $(TARGET) -ffreestanding -fno-pic -Wall -Wextra -Werror
LDFLAGS = -T linker.ld -nostdlib -z max-page-size=16384 -Map=kernel.map
OBJS = entry.o main.o lib.o fdt.o pmm.o vmm.o trap.o timer.o sched.o elf.o proc.o handle.o programs.o console.o selftest.o \
  pipe.o input.o log.o selftest_ipc.o \
  virtio.o blk.o fs.o file.o filecmd.o selftest_fs.o \
  gfx.o font.o fwcfg.o term.o kbd.o desktop.o selftest_gfx.o \
  perm.o perm_sha.o perm_ed25519.o perm_chacha.o perm_sign.o perm_audit.o perm_random.o perm_exec.o selftest_perm.o

PROGRAMS = hello counter spin probe \
  sh echo cat upper wc ps sleep log init service ipctest fstest \
  permtest
USER_ELFS = $(PROGRAMS:%=user/%.elf)

all: kernel.elf
user/%.o: user/%.c user/openos.h syscall.h perm_abi.h
	$(CLANG) $(CFLAGS) -c $< -o $@
user/%.elf: user/%.o user/start.o user/perm_guard.o user/user.ld
	$(LD_LLD) -T user/user.ld -nostdlib -s -z max-page-size=16384 user/start.o user/perm_guard.o $< -o $@
programs.o: $(USER_ELFS)
%.o: %.S
	$(CLANG) $(ASFLAGS) -c $< -o $@
%.o: %.c kernel.h handle.h syscall.h virtio.h blk.h fs.h file.h screen.h gfx.h theme.h perm.h perm_abi.h perm_crypto.h ../VERSION
	$(CLANG) $(CFLAGS) -c $< -o $@
# The public key of the only developer whose signed programs are trusted: 64 hexadecimal digits
# (tools/sign.py public KEYFILE). Empty, the default: no signed program is trusted.
PERM_TRUSTED_KEY ?=
perm_key.stamp: FORCE
	@echo '$(PERM_TRUSTED_KEY)' | cmp -s - $@ || echo '$(PERM_TRUSTED_KEY)' > $@
perm_exec.o: CFLAGS += -DPERM_TRUSTED_KEY=\"$(PERM_TRUSTED_KEY)\"
perm_exec.o: perm_key.stamp
FORCE:
kernel.elf: $(OBJS) linker.ld
	$(LD_LLD) $(LDFLAGS) $(OBJS) -o $@
clean:
	rm -f *.o user/*.o user/*.elf kernel.elf kernel.map perm_key.stamp
.PHONY: all clean FORCE
.PRECIOUS: user/%.o user/%.elf
