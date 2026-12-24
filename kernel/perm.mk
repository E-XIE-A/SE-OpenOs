# Which programs from the disk the kernel accepts: the files of this build, and those signed with one key.

# The public key of the only developer whose signed programs are trusted: 64 hexadecimal digits
# (tools/sign.py public KEYFILE). Empty, the default: no signed program is trusted.
PERM_TRUSTED_KEY ?=
perm_key.stamp: FORCE
	@echo '$(PERM_TRUSTED_KEY)' | cmp -s - $@ || echo '$(PERM_TRUSTED_KEY)' > $@
perm_exec.o: CFLAGS += -DPERM_TRUSTED_KEY=\"$(PERM_TRUSTED_KEY)\"
perm_exec.o: perm_key.stamp

# The SHA-256 of every program for the disk. A program without a line in perm_programs.h does not compile.
PYTHON ?= python3
KNOWN = $(TOOLS:%=bin/%) $(DISK_APPS:%=apps/%) $(ADDON_FILES)
perm_known.h: ../tools/known_programs.py $(KNOWN)
	$(PYTHON) ../tools/known_programs.py $@ $(KNOWN)
perm.o: perm_known.h perm_programs.h

clean: clean-perm
clean-perm:
	rm -f perm_key.stamp perm_known.h
FORCE:
.PHONY: FORCE clean-perm
