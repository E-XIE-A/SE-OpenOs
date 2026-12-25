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
  gfx.o font.o fwcfg.o term.o kbd.o desktop.o selftest_gfx.o selftest_block.o \
  app_load.o app_window.o app_screen.o app_pointer.o app_note.o selftest_app.o \
  phone_screen.o phone_keys.o phone_list.o phone_touch.o \
  perm.o perm_sha.o perm_ed25519.o perm_chacha.o perm_sign.o perm_audit.o perm_random.o perm_exec.o selftest_perm.o \
  net_dev.o net_eth.o net_ip.o net_udp.o net_dhcp.o net_dns.o net_tcp.o net_sys.o net_cmd.o selftest_net.o \
  lab.o lab_user.o

PROGRAMS = hello counter spin probe \
  sh echo cat upper wc ps sleep log init service ipctest fstest \
  permtest ping fetch serve netstat nettest \
  lab_work lab_net lab_rights
# Linked into every program: the entry point and the random value that guards its stack.
START = user/start.o user/perm_guard.o
# Programs with a window (user/app_NAME.c) are linked with the library in applib.c and the kernel's font.
APPS = launcher terminal files editor monitor settings notices apptest
APP_ELFS = $(APPS:%=user/app_%.elf)
APP_LIB = $(START) user/applib.o user/apptouch.o user/app_gfx.o user/app_font.o
# Not built into the kernel: programs with a window that are loaded from the disk (apps/NAME).
DISK_APPS = clock
DISK_ELFS = $(DISK_APPS:%=user/app_%.elf)
USER_ELFS = $(PROGRAMS:%=user/%.elf)

all: kernel.elf
user/%.o: user/%.c user/openos.h user/netlib.h syscall.h perm_abi.h block.h
	$(CLANG) $(CFLAGS) -c $< -o $@
user/lab_work.o user/lab_net.o user/lab_rights.o: user/lab_lib.h user/lab_paths.h
lab.o: user/lab_paths.h
user/%.elf: user/%.o $(START) user/user.ld
	$(LD_LLD) -T user/user.ld -nostdlib -s -z max-page-size=16384 $(START) $< -o $@
user/app_gfx.o: gfx.c gfx.h block.h
	$(CLANG) $(CFLAGS) -c $< -o $@
user/app_font.o: font.c gfx.h
	$(CLANG) $(CFLAGS) -c $< -o $@
user/app_editor.o: user/app_rows.h
user/app_launcher.o: user/app_home.h user/app_icons.h user/lib/tool_date.h
$(APPS:%=user/app_%.o) $(DISK_ELFS:.elf=.o) user/applib.o user/apptouch.o: user/app.h gfx.h theme.h
$(APP_ELFS) $(DISK_ELFS): user/app_%.elf: user/app_%.o $(APP_LIB) user/user.ld
	$(LD_LLD) -T user/user.ld -nostdlib -s -z max-page-size=16384 $(APP_LIB) $< -o $@
programs.o: $(USER_ELFS) $(APP_ELFS)
%.o: %.S
	$(CLANG) $(ASFLAGS) -c $< -o $@
%.o: %.c kernel.h block.h handle.h syscall.h virtio.h blk.h fs.h file.h screen.h gfx.h theme.h app.h app_pointer.h phone.h perm.h perm_abi.h perm_crypto.h net.h lab.h ../VERSION
	$(CLANG) $(CFLAGS) -c $< -o $@
kernel.elf: $(OBJS) linker.ld
	$(LD_LLD) $(LDFLAGS) $(OBJS) -o $@
clean:
	rm -f *.o user/*.o user/*.elf kernel.elf kernel.map
.PHONY: all clean
.PRECIOUS: user/%.o user/%.elf

include tools.mk
include perm.mk
