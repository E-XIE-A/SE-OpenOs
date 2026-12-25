# Programs for the disk: user/bin/NAME.c becomes bin/NAME. They are not part of kernel.elf.
TOOLS = ls cp mv rm mkdir head tail grep sort uniq find hexdump date uptime calc edit addons bench tooltest
# The same, but as add-ons: addons/NAME/NAME, next to addons/NAME/about.
ADDONS = lantern lamps
ADDON_FILES = $(foreach a,$(ADDONS),addons/$(a)/$(a))
TOOL_CFLAGS = $(CFLAGS:-O2=-Os)
TOOL_LIB = $(wildcard user/lib/*.h) user/openos.h syscall.h perm_abi.h block.h
TOOL_LINK = $(LD_LLD) -T user/lib/tool.ld -nostdlib -s -z max-page-size=64

all: tools
tools: $(TOOLS:%=bin/%) $(DISK_APPS:%=apps/%) $(ADDON_FILES)
apps/%: user/app_%.elf
	@mkdir -p apps
	cp $< $@
user/bin/%.o: user/bin/%.c user/bin/copy.h user/bin/game.h $(TOOL_LIB)
	$(CLANG) $(TOOL_CFLAGS) -c $< -o $@
bin/%: user/bin/%.o $(START) user/lib/mem.o user/lib/tool.ld
	@mkdir -p bin
	$(TOOL_LINK) $(START) $< --start-lib user/lib/mem.o --end-lib -o $@
define ADDON
addons/$(1)/$(1): user/bin/$(1).o $$(START) user/lib/mem.o user/lib/tool.ld
	$$(TOOL_LINK) $$(START) $$< --start-lib user/lib/mem.o --end-lib -o $$@
endef
$(foreach a,$(ADDONS),$(eval $(call ADDON,$(a))))

# These are built into the kernel, but use the same library.
TOOL_USERS = cat wc echo sh lab_work lab_net lab_rights
$(TOOL_USERS:%=user/%.o): $(TOOL_LIB)
$(TOOL_USERS:%=user/%.elf): user/%.elf: user/%.o $(START) user/lib/mem.o user/lib/tool.ld
	$(TOOL_LINK) $(START) $< --start-lib user/lib/mem.o --end-lib -o $@

clean: clean-tools
clean-tools:
	rm -f user/bin/*.o user/lib/*.o $(TOOLS:%=bin/%) $(DISK_APPS:%=apps/%) $(ADDON_FILES)
.PHONY: tools clean-tools
.PRECIOUS: user/bin/%.o user/lib/%.o
