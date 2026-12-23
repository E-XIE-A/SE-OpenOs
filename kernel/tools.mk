# Programs for the disk: user/bin/NAME.c becomes bin/NAME. They are not part of kernel.elf.
TOOLS = ls cp mv rm mkdir head tail grep sort uniq find hexdump date uptime calc edit lantern lamps tooltest
TOOL_CFLAGS = $(CFLAGS:-O2=-Os)
TOOL_LIB = $(wildcard user/lib/*.h) user/openos.h syscall.h
TOOL_LINK = $(LD_LLD) -T user/lib/tool.ld -nostdlib -s -z max-page-size=64

all: tools kernel-tools.elf
tools: $(TOOLS:%=bin/%)
user/bin/%.o: user/bin/%.c user/bin/copy.h user/bin/game.h $(TOOL_LIB)
	$(CLANG) $(TOOL_CFLAGS) -c $< -o $@
bin/%: user/bin/%.o user/start.o user/lib/mem.o user/lib/tool.ld
	@mkdir -p bin
	$(TOOL_LINK) user/start.o $< --start-lib user/lib/mem.o --end-lib -o $@

# These are built into the kernel, but use the same library.
TOOL_USERS = cat wc echo sh
$(TOOL_USERS:%=user/%.o): $(TOOL_LIB)
$(TOOL_USERS:%=user/%.elf): user/%.elf: user/%.o user/start.o user/lib/mem.o user/lib/tool.ld
	$(TOOL_LINK) user/start.o $< --start-lib user/lib/mem.o --end-lib -o $@

# For tests on a kernel that cannot start programs from the disk: the same programs built in.
programs-tools.o: programs.S programs_tools.S $(USER_ELFS) $(TOOLS:%=bin/%)
	$(CLANG) $(ASFLAGS) -DTOOL_BUILTIN -c $< -o $@
kernel-tools.elf: $(OBJS:programs.o=programs-tools.o) linker.ld
	$(LD_LLD) $(LDFLAGS:-Map=kernel.map=-Map=tools.map) $(OBJS:programs.o=programs-tools.o) -o $@

clean: clean-tools
clean-tools:
	rm -f user/bin/*.o user/lib/*.o $(TOOLS:%=bin/%) kernel-tools.elf tools.map
.PHONY: tools clean-tools
.PRECIOUS: user/bin/%.o user/lib/%.o
