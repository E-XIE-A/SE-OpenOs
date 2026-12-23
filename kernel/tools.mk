# Programs for the disk: user/bin/NAME.c becomes bin/NAME. They are not part of kernel.elf.
TOOLS = ls cp mv rm mkdir head tail grep sort uniq find hexdump date uptime calc edit lantern lamps tooltest
TOOL_CFLAGS = $(CFLAGS:-O2=-Os)
TOOL_LIB = $(wildcard user/lib/*.h) user/openos.h syscall.h
TOOL_LINK = $(LD_LLD) -T user/lib/tool.ld -nostdlib -s -z max-page-size=64

all: tools
tools: $(TOOLS:%=bin/%) apps/clock
apps/%: user/app_%.elf             # programs with a window, for /apps on the disk
	@mkdir -p apps
	cp $< $@
user/bin/%.o: user/bin/%.c user/bin/copy.h user/bin/game.h $(TOOL_LIB)
	$(CLANG) $(TOOL_CFLAGS) -c $< -o $@
bin/%: user/bin/%.o user/start.o user/lib/mem.o user/lib/tool.ld
	@mkdir -p bin
	$(TOOL_LINK) user/start.o $< --start-lib user/lib/mem.o --end-lib -o $@

# These are built into the kernel, but use the same library.
TOOL_USERS = cat wc echo sh lab_work
$(TOOL_USERS:%=user/%.o): $(TOOL_LIB)
$(TOOL_USERS:%=user/%.elf): user/%.elf: user/%.o user/start.o user/lib/mem.o user/lib/tool.ld
	$(TOOL_LINK) user/start.o $< --start-lib user/lib/mem.o --end-lib -o $@

clean: clean-tools
clean-tools:
	rm -f user/bin/*.o user/lib/*.o $(TOOLS:%=bin/%) apps/clock
.PHONY: tools clean-tools
.PRECIOUS: user/bin/%.o user/lib/%.o
