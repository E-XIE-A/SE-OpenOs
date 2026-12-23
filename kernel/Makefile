CLANG ?= clang
LD_LLD ?= ld.lld
VERSION := $(shell cat ../VERSION)
TARGET = --target=aarch64-none-elf
CFLAGS = $(TARGET) -std=gnu11 -ffreestanding -fno-builtin -fno-stack-protector -fno-pic \
  -fno-omit-frame-pointer -mgeneral-regs-only -mstrict-align -O2 -Wall -Wextra -Werror \
  -DOPENOS_VERSION=\"$(VERSION)\"
ASFLAGS = $(TARGET) -ffreestanding -fno-pic -Wall -Wextra -Werror
LDFLAGS = -T linker.ld -nostdlib -z max-page-size=16384 -Map=kernel.map
OBJS = entry.o main.o lib.o fdt.o pmm.o vmm.o trap.o timer.o sched.o elf.o proc.o handle.o programs.o console.o selftest.o \
  pipe.o input.o log.o selftest_ipc.o \
  virtio.o blk.o fs.o file.o filecmd.o selftest_fs.o \
  gfx.o font.o fwcfg.o term.o kbd.o desktop.o selftest_gfx.o \
  net_dev.o net_eth.o net_ip.o net_udp.o net_dhcp.o net_dns.o net_tcp.o net_sys.o net_cmd.o selftest_net.o

PROGRAMS = hello counter spin probe \
  sh echo cat upper wc ps sleep log init service ipctest fstest \
  ping fetch serve netstat nettest
USER_ELFS = $(PROGRAMS:%=user/%.elf)

all: kernel.elf
user/%.o: user/%.c user/openos.h user/netlib.h syscall.h
	$(CLANG) $(CFLAGS) -c $< -o $@
user/%.elf: user/%.o user/start.o user/user.ld
	$(LD_LLD) -T user/user.ld -nostdlib -s -z max-page-size=16384 user/start.o $< -o $@
programs.o: $(USER_ELFS)
%.o: %.S
	$(CLANG) $(ASFLAGS) -c $< -o $@
%.o: %.c kernel.h handle.h syscall.h virtio.h blk.h fs.h file.h screen.h gfx.h theme.h net.h ../VERSION
	$(CLANG) $(CFLAGS) -c $< -o $@
kernel.elf: $(OBJS) linker.ld
	$(LD_LLD) $(LDFLAGS) $(OBJS) -o $@
clean:
	rm -f *.o user/*.o user/*.elf kernel.elf kernel.map
.PHONY: all clean
.PRECIOUS: user/%.o user/%.elf
