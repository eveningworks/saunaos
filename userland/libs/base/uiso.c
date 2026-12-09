// ISO 9660 disc images, before mounting -- see base/uiso.h.
#include "base/uiso.h"
#include "base/ucue.h"
#include "kutf8.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define ISO_BLOCK 2048
#define VD_FIRST 16
#define VD_LAST 100     // the kernel's bound, Linux isofs's

#define RAW_SECTOR 2352

// Logical block b: at b*2048, or a raw image's (skip > 0) user data in sector b.
static int read_block(int fd, unsigned skip, unsigned b, unsigned char *buf) {
    off_t at = skip ? (off_t)b * RAW_SECTOR + skip : (off_t)b * ISO_BLOCK;
    if (lseek(fd, at, SEEK_SET) < 0) return 0;
    return read(fd, buf, ISO_BLOCK) == ISO_BLOCK;
}

// A raw image's user-data offset (16 MODE1, 24 MODE2), the kernel's test: sector 0's sync bytes and
// mode, and no descriptor where a cooked image has one. 0 for a cooked one.
static unsigned raw_skip(int fd, unsigned char *buf) {
    static const unsigned char SYNC[12] = { 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0 };
    if (lseek(fd, 0, SEEK_SET) < 0 || read(fd, buf, 16) != 16 || memcmp(buf, SYNC, sizeof SYNC) ||
        (buf[15] != 1 && buf[15] != 2))
        return 0;
    unsigned mode = buf[15];
    if (read_block(fd, 0, VD_FIRST, buf) && !memcmp(buf + 1, "CD001", 5)) return 0;
    return mode == 1 ? 16 : 24;
}

// Walks the descriptor set: 1 with the label when there is a primary one.
static int scan(const char *path, char *label, size_t cap) {
    int sheet;
    char *data = ucue_data_file(path, &sheet);
    if (!data) return errno == ENOEXEC ? 0 : -1;       // a sheet with no data track is no disc
    int fd = open(data, O_RDONLY);
    free(data);
    if (fd < 0) return -1;
    unsigned char *vd = malloc(ISO_BLOCK);
    if (!vd) { close(fd); return -1; }
    char plain[33] = "";
    unsigned skip = raw_skip(fd, vd);
    int primary = 0, joliet = 0;
    for (unsigned b = VD_FIRST; b < VD_LAST && read_block(fd, skip, b, vd); b++) {
        if (memcmp(vd + 1, "CD001", 5) != 0 || vd[0] == 255) break;
        if (vd[0] == 1 && !primary) {
            primary = 1;
            int n = 32;
            while (n > 0 && (vd[40 + n - 1] == ' ' || vd[40 + n - 1] == 0)) n--;
            memcpy(plain, vd + 40, (size_t)n);
            plain[n] = 0;
        } else if (vd[0] == 2 && vd[88] == '%' && vd[89] == '/' &&
                   (vd[90] == '@' || vd[90] == 'C' || vd[90] == 'E') && label && cap) {
            int units = 16;
            while (units > 0 && vd[40 + 2 * units - 2] == 0 &&
                   (vd[40 + 2 * units - 1] == ' ' || vd[40 + 2 * units - 1] == 0)) units--;
            unsigned char le[32];
            for (int i = 0; i < units; i++) { le[2 * i] = vd[41 + 2 * i]; le[2 * i + 1] = vd[40 + 2 * i]; }
            joliet = kutf8_from_utf16le(le, units, label, (int)cap) >= 0;
        }
    }
    close(fd);
    free(vd);
    if (!primary) return 0;
    if (label && cap && !joliet) {
        // A-characters, but a disc is untrusted: keep what prints.
        size_t k = 0;
        for (const char *p = plain; *p && k + 1 < cap; p++)
            if ((unsigned char)*p >= 0x20 && (unsigned char)*p < 0x7f) label[k++] = *p;
        label[k] = 0;
    }
    return 1;
}

int uiso_is_image(const char *path) { return scan(path, 0, 0); }

int uiso_label(const char *path, char *out, size_t cap) {
    if (cap) out[0] = 0;
    return scan(path, out, cap) == 1 ? 0 : -1;
}
