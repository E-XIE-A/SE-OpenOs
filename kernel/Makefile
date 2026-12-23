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
  gfx.o font.o fwcfg.o term.o kbd.o desktop.o selftest_gfx.o

# Programs for the disk: user/bin/NAME.c becomes bin/NAME. They are not part of kernel.elf.
TOOLS = ls cp mv rm mkdir head tail grep sort uniq find hexdump date uptime calc edit lantern lamps tooltest
TOOL_CFLAGS = $(CFLAGS:-O2=-Os)
TOOL_LIB = $(wildcard user/lib/*.h) user/openos.h syscall.h
TOOL_LINK = $(LD_LLD) -T user/lib/tool.ld -nostdlib -s -z max-page-size=64

PROGRAMS = hello counter spin probe \
  sh echo cat upper wc ps sleep log init service ipctest fstest
USER_ELFS = $(PROGRAMS:%=user/%.elf)

all: kernel.elf tools kernel-tools.elf
tools: $(TOOLS:%=bin/%)
user/bin/%.o: user/bin/%.c user/bin/copy.h user/bin/game.h $(TOOL_LIB)
	$(CLANG) $(TOOL_CFLAGS) -c $< -o $@
bin/%: user/bin/%.o user/start.o user/lib/mem.o user/lib/tool.ld
	@mkdir -p bin
	$(TOOL_LINK) user/start.o $< --start-lib user/lib/mem.o --end-lib -o $@
# These are built in, but use the same library.
TOOL_USERS = cat wc echo sh
$(TOOL_USERS:%=user/%.o): $(TOOL_LIB)
$(TOOL_USERS:%=user/%.elf): user/%.elf: user/%.o user/start.o user/lib/mem.o user/lib/tool.ld
	$(TOOL_LINK) user/start.o $< --start-lib user/lib/mem.o --end-lib -o $@
# For tests on a kernel that cannot start programs from the disk: the same programs built in.
programs-tools.o: programs.S $(USER_ELFS) $(TOOLS:%=bin/%)
	$(CLANG) $(ASFLAGS) -DTOOL_BUILTIN -c $< -o $@
kernel-tools.elf: $(OBJS:programs.o=programs-tools.o) linker.ld
	$(LD_LLD) $(LDFLAGS:kernel.map=tools.map) $(OBJS:programs.o=programs-tools.o) -o $@
user/%.o: user/%.c user/openos.h syscall.h
	$(CLANG) $(CFLAGS) -c $< -o $@
user/%.elf: user/%.o user/start.o user/user.ld
	$(LD_LLD) -T user/user.ld -nostdlib -s -z max-page-size=16384 user/start.o $< -o $@
programs.o: $(USER_ELFS)
%.o: %.S
	$(CLANG) $(ASFLAGS) -c $< -o $@
%.o: %.c kernel.h handle.h syscall.h virtio.h blk.h fs.h file.h screen.h gfx.h theme.h ../VERSION
	$(CLANG) $(CFLAGS) -c $< -o $@
kernel.elf: $(OBJS) linker.ld
	$(LD_LLD) $(LDFLAGS) $(OBJS) -o $@
clean:
	rm -f *.o user/*.o user/*.elf user/bin/*.o user/lib/*.o $(TOOLS:%=bin/%) kernel.elf kernel-tools.elf kernel.map tools.map
.PHONY: all clean tools
.PRECIOUS: user/bin/%.o user/lib/%.o user/%.o user/%.elf
