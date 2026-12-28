# SaunaOS programs built for Linux (docs/design/linux-port-design.md).
#
# THE SAME OBJECTS AS THE ORDINARY BUILD, linked another way: a program's
# own .o files, the toolkit's archives and libc.a are the ones /bin's ELFs
# are made of. Two things differ, and they are the whole port at this level:
# rt/sys.c compiled with linux/include/ first (its syscall instruction
# becomes a call), and linux/shim/, which answers that call.
#
# Static, on rt/link.ld as init is: nothing of the host's libc is loaded.

LINUX_B = $(BUILD)/linux
# Both are variables so the check's positive controls can build a broken copy
# elsewhere (tools/hostchecks/linux_shim_hostcheck.py).
LINUX_SHIM_DIR = linux/shim

LINUX_CFLAGS = $(subst $(LIBC_INCLUDES),-Ilinux/include $(LIBC_INCLUDES),$(USERLAND_CFLAGS))
# The shim runs before %fs exists and under libc's own locks (shim.h), so
# its path buffers are on the stack, a page each.
LINUX_SHIM_CFLAGS = $(LINUX_CFLAGS) -fno-stack-protector -Wframe-larger-than=16384 -I$(LINUX_SHIM_DIR)

LINUX_SHIM_OBJS = $(patsubst $(LINUX_SHIM_DIR)/%.c,$(LINUX_B)/shim/%.o,$(wildcard $(LINUX_SHIM_DIR)/*.c))
LINUX_RT_REST = $(BUILD)/userland/libs/rt/stack_chk.o $(BUILD)/userland/libs/rt/sigtramp.o $(BUILD)/userland/libs/rt/tls.o
LINUX_RT = $(BUILD)/userland/libs/rt/crt0.o $(LINUX_B)/sys.o $(LINUX_SHIM_OBJS) $(LINUX_RT_REST)

# What is built, by its object's name under userland/. A new one is a word here.
LINUX_PROGS = utils/w16/w16 services/fontd/fontd
# The conformance tests and what they start are linux_shim_hostcheck.py's list.
LINUX_TEST_PROGS = $(shell python3 tools/hostchecks/linux_shim_hostcheck.py --programs)

$(LINUX_B)/shim/%.o: $(LINUX_SHIM_DIR)/%.c linux/linux.mk $(BUILD)/.sanitize-flag
	@mkdir -p $(dir $@)
	$(CC) $(LINUX_SHIM_CFLAGS) $< -o $@

$(LINUX_B)/sys.o: userland/libs/rt/sys.c linux/include/rt/syscall_entry.h linux/linux.mk $(BUILD)/.sanitize-flag
	@mkdir -p $(dir $@)
	$(CC) $(LINUX_CFLAGS) $< -o $@

LINUX_LINK = $(LD) --gc-sections --eh-frame-hdr -z max-page-size=4096 -T userland/libs/rt/link.ld -nostdlib -o $@

# Page-aligned in the FILE too (no -n): Linux maps a segment where its
# offset and address agree modulo a page, and refuses one that does not.
$(LINUX_B)/%.elf: $(BUILD)/userland/%.o $(LINUX_RT) userland/libs/rt/link.ld linux/linux.mk $(TOOLKIT_A) $(LIBC) $$(call uextra,$$*)
	@mkdir -p $(dir $@)
	$(LINUX_LINK) $(BUILD)/userland/libs/rt/crt0.o $< $(call uextra,$*) $(LINUX_B)/sys.o $(LINUX_SHIM_OBJS) $(LINUX_RT_REST) \
	    $(TOOLKIT_A) $(LIBC)

# The desktop's half (linux/host/), a SaunaOS program too: it links as they do.
$(LINUX_B)/host/%.o: linux/host/%.c linux/linux.mk $(BUILD)/.sanitize-flag
	@mkdir -p $(dir $@)
	$(CC) $(LINUX_CFLAGS) $< -o $@

$(LINUX_B)/own/%.o: linux/tests/%.c linux/linux.mk $(BUILD)/.sanitize-flag
	@mkdir -p $(dir $@)
	$(CC) $(LINUX_CFLAGS) $< -o $@

$(LINUX_B)/own/%.elf: $(LINUX_B)/own/%.o $(LINUX_RT) userland/libs/rt/link.ld linux/linux.mk $(TOOLKIT_A) $(LIBC)
	$(LINUX_LINK) $(BUILD)/userland/libs/rt/crt0.o $< $(LINUX_B)/sys.o $(LINUX_SHIM_OBJS) $(LINUX_RT_REST) $(TOOLKIT_A) $(LIBC)

$(LINUX_B)/host/saunaos-host.elf: $(LINUX_B)/host/host.o $(LINUX_RT) userland/libs/rt/link.ld linux/linux.mk $(TOOLKIT_A) $(LIBC)
	$(LINUX_LINK) $(BUILD)/userland/libs/rt/crt0.o $< $(LINUX_B)/sys.o $(LINUX_SHIM_OBJS) $(LINUX_RT_REST) $(TOOLKIT_A) $(LIBC)

.PHONY: linux linux-tests
linux: $(LINUX_B)/root/.saunaos-root
linux-tests: linux $(LINUX_B)/own/shim_test.elf $(patsubst %,$(LINUX_B)/%.elf,$(LINUX_TEST_PROGS))

# THE ROOT: SaunaOS's own /bin, /usr and /etc, which a program finds from
# where it runs (linux/shim/path.c). From the same data/ the image is seeded
# from; the marker is last, so a half-made root is not one.
LINUX_ROOT_ELFS = $(LINUX_B)/host/saunaos-host.elf $(patsubst %,$(LINUX_B)/%.elf,$(LINUX_PROGS))
LINUX_ROOT_DATA = tools/gen/gen_kbs.py data/etc/timezones userland/utils/w16/samples/dos/musicdisc.cue \
                  $(wildcard linux/etc/settings.d/*.conf data/fonts/*.ttf data/fonts/LICENSE-*.txt data/usr/share/settings/*.conf data/usr/share/themes/*.theme \
                    data/usr/share/sounds/* data/icons/*.qoi userland/utils/w16/samples/*.asm userland/utils/w16/samples/dos/*.asm)

$(LINUX_B)/root/.saunaos-root: $(LINUX_ROOT_ELFS) $(LINUX_ROOT_DATA) linux/stage_root.sh
	bash linux/stage_root.sh $(LINUX_B)/root $(LINUX_ROOT_ELFS)
	@touch $@
