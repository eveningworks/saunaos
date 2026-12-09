// The Ogg Vorbis codec: stb_vorbis (userland/third_party/stbvorbis/, public
// domain or MIT), vendored byte for byte and compiled into this file alone,
// as uopl.c takes Nuked-OPL3. A disc image's music comes as .ogg tracks
// beside its .cue as often as WAVE or FLAC (base/ucue.h).
//
// THE FILE IS UNTRUSTED: stb_vorbis checks what it reads, and a file it
// cannot make sense of is refused at open (-EINVAL), not played as noise.
// More than two channels are mixed down to stereo by the decoder itself.
#include "media/usnd.h"
#include "media/usnd_internal.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-value"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wtype-limits"
#pragma GCC diagnostic ignored "-Wold-style-declaration"
#pragma GCC diagnostic ignored "-Wframe-larger-than="   // one 2.5 KiB frame of upstream's: the stack grows
#include "../../third_party/stbvorbis/upstream/stb_vorbis.c"
#pragma GCC diagnostic pop

#define OGG_SLICE 1024              // frames decoded a pass: 4 KiB of shorts, bounding one read

struct ogg {
    stb_vorbis *v;
    int channels;                   // what the decoder hands out: 1 or 2
    short buf[OGG_SLICE * 2];
};

static int ogg_probe(const uint8_t *d, size_t n) {
    // A stream's first Ogg page (version 0, beginning-of-stream set): the probe sees 16 bytes, too few to
    // reach the packet, so an Ogg of Opus or FLAC is claimed too and refused at open.
    return n >= 6 && memcmp(d, "OggS", 4) == 0 && d[4] == 0 && (d[5] & 2);
}

static int ogg_open(struct usnd_stream *s) {
    int fd = dup(s->fd);
    FILE *f = fd < 0 ? 0 : fdopen(fd, "rb");
    if (!f) {
        if (fd >= 0) close(fd);
        usnd_fail("out of memory");
        return -ENOMEM;
    }
    int err = 0;
    stb_vorbis *v = stb_vorbis_open_file(f, 1, &err, 0);
    if (!v) {                                         // closed by stb_vorbis already: close_on_free
        usnd_fail(err == VORBIS_outofmem ? "out of memory" : "not a Vorbis stream it can read");
        return err == VORBIS_outofmem ? -ENOMEM : -EINVAL;
    }
    stb_vorbis_info info = stb_vorbis_get_info(v);
    struct ogg *p = malloc(sizeof *p);
    if (!p || !info.sample_rate || info.channels < 1) {
        free(p);
        stb_vorbis_close(v);
        usnd_fail(p ? "a Vorbis stream with no rate or channels" : "out of memory");
        return p ? -EINVAL : -ENOMEM;
    }
    p->v = v;
    p->channels = info.channels > 2 ? 2 : info.channels;
    s->priv = p;
    s->fmt.rate = info.sample_rate;
    s->fmt.channels = (uint16_t)p->channels;
    s->fmt.bits = 16;
    s->frames = stb_vorbis_stream_length_in_samples(v);
    snprintf(s->detail, sizeof s->detail, "Vorbis %s %u Hz", info.channels == 1 ? "mono" : info.channels == 2 ? "stereo"
             : "multichannel", info.sample_rate);
    return 0;
}

static long ogg_read(struct usnd_stream *s, int32_t *dst, long frames) {
    struct ogg *p = s->priv;
    if (frames > OGG_SLICE) frames = OGG_SLICE;
    int got = stb_vorbis_get_samples_short_interleaved(p->v, p->channels, p->buf, (int)frames * p->channels);
    if (got <= 0) return 0;
    for (long i = 0; i < (long)got * p->channels; i++) dst[i] = (int32_t)((uint32_t)(uint16_t)p->buf[i] << 16);
    return got;
}

static int ogg_seek(struct usnd_stream *s, uint64_t frame) {
    struct ogg *p = s->priv;
    if (frame > UINT32_MAX) frame = UINT32_MAX;
    return stb_vorbis_seek(p->v, (unsigned)frame) ? 0 : -EINVAL;
}

static void ogg_close(struct usnd_stream *s) {
    struct ogg *p = s->priv;
    if (!p) return;
    stb_vorbis_close(p->v);
    free(p);
    s->priv = 0;
}

const struct usnd_codec usnd_codec_ogg = {
    .name  = "ogg",
    .probe = ogg_probe,
    .open  = ogg_open,
    .read  = ogg_read,
    .seek  = ogg_seek,
    .close = ogg_close,
};
