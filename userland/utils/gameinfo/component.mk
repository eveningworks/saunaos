# utils/gameinfo/ -> /bin/gameinfo. Every .c here is linked in;
# gameinfo.c has main(). Fields: Makefile, "component manifests".
# The kept file's reader, shared with Retro Launcher; it downloads, hence libhttp.
EXTRA = common/gameinfo
ULIBS = $(LIBHTTP_SO) $(LIBSSL_SO) $(BUILD)/lib/libhash.so
