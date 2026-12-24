#include "media/ufilemagic.h"
#include "media/uimg.h"
#include "media/usnd.h"
#include "media/uvid.h"
#include "base/uiso.h"
#include "base/uutf8.h"
#include <ctype.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define LOOK (64 * 1024)   // the bytes read: a tar's mark is at 257, text wants a sample

static int starts(const uint8_t *d, size_t n, size_t at, const char *magic, size_t len) {
    return n >= at + len && !memcmp(d + at, magic, len);
}

// Formats a few bytes settle. After the media probes, before text.
static const struct { uint16_t at, len; const char *magic, *what; } MAGIC[] = {
    { 0, 4, "PK\x03\x04", "ZIP archive" },
    { 0, 4, "PK\x05\x06", "ZIP archive, empty" },
    { 0, 2, "\x1f\x8b", "gzip compressed data" },
    { 0, 3, "BZh", "bzip2 compressed data" },
    { 0, 6, "\xfd" "7zXZ\0", "XZ compressed data" },
    { 0, 4, "\x28\xb5\x2f\xfd", "Zstandard compressed data" },
    { 0, 6, "7z\xbc\xaf\x27\x1c", "7-Zip archive" },
    { 257, 5, "ustar", "tar archive" },
    { 0, 8, "!<arch>\n", "static library" },
    { 0, 5, "%PDF-", "PDF document" },
    { 0, 4, "\0\1\0\0", "TrueType font" },
    { 0, 4, "ttcf", "TrueType font collection" },
    { 0, 4, "OTTO", "OpenType font" },
    { 0, 4, "wOF2", "WOFF2 font" },
    { 0, 8, "SZDD\x88\xf0\x27\x33", "Microsoft compressed data" },
    { 0, 4, "\x3f\x5f\x03\x00", "Windows help file" },
};

static void upper(char *out, size_t cap, const char *s) {
    size_t i = 0;
    for (; s[i] && i + 1 < cap; i++) out[i] = (char)toupper((unsigned char)s[i]);
    out[i] = '\0';
}

static void length(char *out, size_t cap, uint32_t ms) {
    unsigned s = (ms + 500) / 1000;
    if (!ms) out[0] = '\0';
    else snprintf(out, cap, ", %u:%02u", s / 60, s % 60);
}

static int media(const char *path, const uint8_t *d, size_t n, char *out, size_t cap) {
    char kind[24], len[16];
    const struct uimg_codec *c = uimg_probe(d, n);
    if (c) {
        struct uimg_info i;
        upper(kind, sizeof kind, c->name);
        if (uimg_load_info(path, &i) != 0) snprintf(out, cap, "%s image, damaged or not supported", kind);
        else if (i.frames > 1) snprintf(out, cap, "%s image, %d x %d, %d frames", kind, i.w, i.h, i.frames);
        else snprintf(out, cap, "%s image, %d x %d", kind, i.w, i.h);
        return 1;
    }
    if (uvid_probe(d, n)) {
        struct uvid_info i;
        if (uvid_load_info(path, &i) != 0) { snprintf(out, cap, "video, damaged or not supported"); return 1; }
        upper(kind, sizeof kind, i.container);
        length(len, sizeof len, i.ms);
        snprintf(out, cap, "%s video, %d x %d, %s%s", kind, i.w, i.h, i.detail, len);
        return 1;
    }
    if (usnd_probe_sound(d, n)) {
        struct usnd_info i;
        if (usnd_load_info(path, &i) != 0) { snprintf(out, cap, "sound, damaged or not supported"); return 1; }
        upper(kind, sizeof kind, i.format);
        length(len, sizeof len, i.ms);
        snprintf(out, cap, "%s sound, %s%s", kind, i.detail, len);
        return 1;
    }
    return 0;
}

static const char *machine(unsigned m) {
    switch (m) {
    case EM_X86_64: return "x86-64";
    case EM_386:    return "80386";
    case 183:       return "ARM64";
    default:        return "another processor";
    }
}

static void elf(const uint8_t *d, size_t n, char *out, size_t cap) {
    Elf64_Ehdr h;
    if (n < sizeof h) { snprintf(out, cap, "ELF file, cut short"); return; }
    memcpy(&h, d, sizeof h);   // e_type and e_machine stand at the same place in a 32-bit header
    const char *bits = d[4] == 2 ? "64-bit" : "32-bit", *what = "file";
    int interp = 0, pie = 0;
    for (unsigned i = 0; d[4] == 2 && h.e_phentsize == sizeof(Elf64_Phdr) && i < h.e_phnum; i++) {
        Elf64_Phdr p;
        if (h.e_phoff > n || (i + 1) * sizeof p > n - h.e_phoff) break;
        memcpy(&p, d + h.e_phoff + i * sizeof p, sizeof p);
        if (p.p_type == PT_INTERP) interp = 1;
    }
    // A library has no entry point; a static position-independent program does.
    pie = d[4] == 2 && h.e_entry != 0;
    if (h.e_type == ET_REL) what = "object file";
    else if (h.e_type == ET_EXEC) what = "program";
    else if (h.e_type == ET_DYN) what = interp || pie ? "program" : "shared library";
    else if (h.e_type == ET_CORE) what = "core dump";
    snprintf(out, cap, "ELF %s %s, %s%s", bits, what, machine(h.e_machine), interp ? ", dynamically linked" : "");
}

static void dos(const uint8_t *d, size_t n, char *out, size_t cap) {
    uint32_t at = 0;
    if (n >= 64) memcpy(&at, d + 60, 4);
    const char *what = "DOS program";
    if (at >= 64 && at < n) {
        if (starts(d, n, at, "PE\0\0", 4)) what = "Windows program (PE)";
        else if (starts(d, n, at, "NE", 2)) what = "Windows 3 program (NE)";
        else if (starts(d, n, at, "LE", 2) || starts(d, n, at, "LX", 2)) what = "DOS or Windows 32-bit program (LE)";
    }
    snprintf(out, cap, "%s", what);
}

// Text: no NUL and no control character a terminal would not know. `whole`
// says the sample is the file, so a sequence cut at its end is not a cut.
static int text(const uint8_t *d, size_t n, int whole, char *out, size_t cap) {
    if (starts(d, n, 0, "\xff\xfe", 2) || starts(d, n, 0, "\xfe\xff", 2)) {
        snprintf(out, cap, "UTF-16 text");
        return 1;
    }
    int high = 0, bad = 0, crlf = 0;
    for (size_t i = 0; i < n;) {
        uint8_t c = d[i];
        if (c < 0x20 && !strchr("\t\n\v\f\r\b\a\x1b", c)) return 0;
        if (c == 0 || c == 0x7f) return 0;
        if (c == '\r' && i + 1 < n && d[i + 1] == '\n') crlf = 1;
        if (c < 0x80) { i++; continue; }
        int len = 1;
        uutf8_decode((const char *)d + i, (int)(n - i > 4 ? 4 : n - i), &len);
        if (len > 1) high = 1;
        else if (whole || n - i >= 4) bad = 1;
        i += (size_t)(len > 0 ? len : 1);
    }
    const char *enc = bad ? "8-bit text, not UTF-8" : high ? "UTF-8 text" : "ASCII text";
    if (starts(d, n, 0, "#!", 2)) {
        char who[64];
        size_t k = 0, i = 2;
        while (i < n && (d[i] == ' ' || d[i] == '\t')) i++;
        while (i < n && d[i] > ' ' && k + 1 < sizeof who) who[k++] = (char)d[i++];
        who[k] = '\0';
        snprintf(out, cap, "%s script, %s%s", who, enc, crlf ? ", CRLF line ends" : "");
    } else {
        snprintf(out, cap, "%s%s", enc, crlf ? ", CRLF line ends" : "");
    }
    return 1;
}

static void look(const char *path, const uint8_t *d, size_t n, int whole, char *out, size_t cap) {
    if (starts(d, n, 0, "\x7f" "ELF", 4)) { elf(d, n, out, cap); return; }
    if (media(path, d, n, out, cap)) return;
    for (size_t i = 0; i < sizeof MAGIC / sizeof MAGIC[0]; i++)
        if (starts(d, n, MAGIC[i].at, MAGIC[i].magic, MAGIC[i].len)) {
            snprintf(out, cap, "%s", MAGIC[i].what);
            return;
        }
    char label[64];
    if (uiso_is_image(path)) {
        if (uiso_label(path, label, sizeof label) == 0 && label[0]) snprintf(out, cap, "CD image, \"%s\"", label);
        else snprintf(out, cap, "CD image");
        return;
    }
    if (starts(d, n, 0, "MZ", 2)) { dos(d, n, out, cap); return; }
    if (text(d, n, whole, out, cap)) return;
    snprintf(out, cap, "data");
}

int ufilemagic(const char *path, char *out, size_t cap) {
    struct stat st;
    if (stat(path, &st) != 0) return -errno;
    if (S_ISDIR(st.st_mode)) { snprintf(out, cap, "directory"); return 0; }
    if (S_ISCHR(st.st_mode)) { snprintf(out, cap, "character device"); return 0; }   // never read: it may block
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -errno;
    uint8_t *d = malloc(LOOK);
    size_t n = 0;
    int err = d ? 0 : ENOMEM;
    while (!err && n < LOOK) {
        ssize_t r = read(fd, d + n, LOOK - n);
        if (r < 0) err = errno;
        if (r <= 0) break;
        n += (size_t)r;
    }
    close(fd);
    if (!err) {
        if (!n) snprintf(out, cap, "empty");
        else look(path, d, n, n < LOOK, out, cap);
    }
    free(d);
    return -err;
}
