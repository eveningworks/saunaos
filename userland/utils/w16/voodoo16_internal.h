// voodoo16_internal.h -- the 3dfx Voodoo Graphics' state, shared by its three files
// (docs/design/voodoo-design.md): voodoo16.c the card on the bus, its window, time and picture;
// voodoo16_raster.c the FBI's triangle setup and pixel pipeline; voodoo16_tmu.c the TMU's texture
// memory, its tables and its texel fetch. Nothing here names a DOS machine, so a host check drives
// the chip with registers alone (tools/w16/voodoo_cases.c).
#ifndef VOODOO16_INTERNAL_H
#define VOODOO16_INTERNAL_H

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>

#define FB_BYTES  (2u << 20)
#define FB_PIXELS (FB_BYTES / 2)
#define TMU_BYTES (2u << 20)
#define CHIP_FBI 1u
#define CHIP_TMU0 2u
#define VOODOO16_FRAME_BUCKETS 5                       // as dos16.h's, which says what each holds
#define VOODOO16_BUSY_BUCKETS 7

// Register indices (a register's byte offset / 4), as the SST-1 spec names them.
enum {
    R_STATUS = 0x000 / 4, R_VERTEX_AX = 0x008 / 4, R_VERTEX_AY, R_VERTEX_BX, R_VERTEX_BY, R_VERTEX_CX,
    R_VERTEX_CY, R_STARTR = 0x020 / 4, R_STARTG, R_STARTB, R_STARTZ, R_STARTA, R_STARTS, R_STARTT, R_STARTW,
    R_DRDX = 0x040 / 4, R_DGDX, R_DBDX, R_DZDX, R_DADX, R_DSDX, R_DTDX, R_DWDX,
    R_DRDY = 0x060 / 4, R_DGDY, R_DBDY, R_DZDY, R_DADY, R_DSDY, R_DTDY, R_DWDY,
    R_TRIANGLE = 0x080 / 4, R_FVERTEX_AX = 0x088 / 4, R_FTRIANGLE = 0x100 / 4, R_FBZCOLORPATH = 0x104 / 4,
    R_FOGMODE = 0x108 / 4, R_ALPHAMODE = 0x10C / 4, R_FBZMODE = 0x110 / 4, R_LFBMODE = 0x114 / 4,
    R_CLIPLR = 0x118 / 4, R_CLIPY = 0x11C / 4, R_NOP = 0x120 / 4, R_FASTFILL = 0x124 / 4, R_SWAP = 0x128 / 4,
    R_FOGCOLOR = 0x12C / 4, R_ZACOLOR = 0x130 / 4, R_CHROMAKEY = 0x134 / 4, R_STIPPLE = 0x140 / 4,
    R_COLOR0 = 0x144 / 4, R_COLOR1 = 0x148 / 4, R_PIXELSIN = 0x14C / 4, R_CHROMAFAIL, R_ZFUNCFAIL,
    R_AFUNCFAIL, R_PIXELSOUT = 0x15C / 4, R_FOGTABLE = 0x160 / 4,
    R_FBIINIT4 = 0x200 / 4, R_VRETRACE = 0x204 / 4, R_BACKPORCH = 0x208 / 4, R_VIDEODIM = 0x20C / 4,
    R_FBIINIT0 = 0x210 / 4, R_FBIINIT1 = 0x214 / 4, R_FBIINIT2 = 0x218 / 4, R_FBIINIT3 = 0x21C / 4,
    R_HSYNC = 0x220 / 4, R_VSYNC = 0x224 / 4, R_CLUTDATA = 0x228 / 4, R_DACDATA = 0x22C / 4,
    R_TMU_FIRST = 0x300 / 4, R_TEXMODE = R_TMU_FIRST, R_TLOD, R_TDETAIL, R_TEXBASE, R_TEXBASE1, R_TEXBASE2,
    R_TEXBASE38, R_TREXINIT0, R_TREXINIT1, R_NCC = 0x324 / 4, R_NCC_END = 0x384 / 4,
};

static inline unsigned vbits(uint32_t v, unsigned at, unsigned n) { return v >> at & ((1u << n) - 1); }

// The texture a TMU's registers describe, recomputed when one of them changes (MAME's
// rasterizer_texture::recompute()): where each LOD starts, its size, the LOD limits, and the table
// that turns a texel of the format into ARGB.
struct voodoo16_tex {
    const uint32_t *lookup;
    uint32_t lodoffset[9];
    int32_t lodmin, lodmax, lodbias, detailmax, detailbias, detailscale;   // LODs in 24.8
    uint16_t lodmask;                                   // the LODs present, bit per LOD
    uint8_t wmask, hmask;                               // LOD 0's width and height, less one
};

struct voodoo16_tmu {
    uint32_t reg[256];                                  // the 0x300 block's, indexed as the FBI's are
    int64_t s, t, w, dsdx, dtdx, dwdx, dsdy, dtdy, dwdy;   // the iterated S, T and W: 32 fraction bits
    uint8_t *ram;                                       // TMU_BYTES of texture memory
    uint32_t palette[2][256];                           // P8's RGB, and the same entries as 6-6-6-6 ARGB
    uint32_t ncc[2][256];                               // each NCC table's 256 texels, as ARGB
    uint8_t ncc_dirty[2], tex_dirty;
    struct voodoo16_tex tex;
};

struct voodoo16 {
    uint8_t cfg[256];                                   // PCI configuration space, little-endian
    int bar_sizing;                                     // BAR0 written all ones: it reads back its size
    uint32_t reg[256];                                  // the FBI's registers
    int64_t w, dwdx, dwdy;                              // the FBI's iterated W, 32 fraction bits
    struct voodoo16_tmu tmu0;
    uint8_t fogblend[64], fogdelta[64];                 // the fog table, its 64 entries
    uint8_t dac_reg[8], dac_read;
    uint32_t clut[33];
    uint16_t *fb;                                       // FB_BYTES: colour buffers and the depth buffer
    // The layout fbiInit1 and fbiInit2 set (MAME's recompute_video_memory()): each colour buffer's
    // start and the depth buffer's, in pixels; ~0 none. Front and back index rgb[].
    uint32_t rgb[3], aux, rowpixels;
    int front, back;
    // Swaps: those written and not yet done; the retraces the swap at the FIFO's head still waits
    // for (0: none waits); the frame the last retrace began. While a swap waits, the writes behind it
    // wait too, in `fifo` from `fifo_head` on, as the SST-1's FIFO holds them (voodoo16.c).
    unsigned swaps_pending, wait_left;
    uint64_t frame_seen;
    struct voodoo16_cmd { uint32_t off, data, mask; } *fifo;
    unsigned fifo_head, fifo_len, fifo_cap;
    int draining;
    unsigned polls;                                     // status reads since the last write to the window
    // THE RENDER THREAD (w16's window; voodoo16.c): every FIFO'd write goes through `ring` to it, the
    // CPU thread writing ring_w, the render thread ring_done, both atomically; a swap at the retrace
    // waits on cv_retrace for `retraces`, which the CPU thread's emulated clock counts. `force` lets a
    // waiting swap go at once (the CPU thread waiting for the chip, which would otherwise never see
    // the retrace it waits for). Under `mu`: retraces, the waits and quit.
    int threaded;
    pthread_t thread;
    pthread_mutex_t mu;
    pthread_cond_t cv_work, cv_retrace;
    struct voodoo16_cmd *ring;
    uint64_t retraces, park_until;                      // park_until: the retrace a parked swap waits for
    int sleeping, force, quit, parked;                  // parked: waiting for a retrace
    uint64_t swap_due;                                  // the retrace the last swap was for: the next waits for it
    // ring_w (with done_seen, the CPU thread's last look at ring_done) and ring_done A CACHE LINE APART:
    // the render thread stores ring_done after every write it does, and on one line with ring_w each
    // push missed -- a movie's pixels, one store each, were mostly that.
    _Alignas(64) uint64_t ring_w, done_seen;
    // The CPU thread's: the retrace at which a chip that drew in no time would have done the last swap
    // written, and that swap's interval -- what `status` says of a waiting swap (shown_wait()).
    uint64_t shown_due;
    unsigned shown_n;
    uint64_t early;                                     // swaps the render thread did before their retrace (dos16_check)
    _Alignas(64) uint64_t ring_done;
    _Alignas(64) int ring_end_;                         // nothing after ring_done on its line
    // THE HELPER that draws a big triangle's odd rows beside the render thread (voodoo16_raster.c):
    // `job` is the triangle while job_seq is ahead of job_done.
    int split;
    pthread_t helper;
    pthread_mutex_t hmu;
    pthread_cond_t hcv;
    void *job;
    uint64_t job_seq, job_done;
    int hquit, hsleeping;
    // Since the card was fitted, for `w16 --stats`: swaps done, triangles and pixels drawn, the TSC
    // cycles drawing took. picture_gen moves whenever what the monitor shows may have: a swap, a draw
    // into the front buffer, the CLUT or the video registers -- a picture with the same one is skipped.
    uint64_t swaps, triangles, pixels, draw_tsc, picture_gen;
    // Where a frame's time goes, for the same: the CPU thread's waits for the chip (cpu_*: a status
    // read settling, the ring full, a flush), and each frame swap to swap on the thread drawing it,
    // split into parked at the retrace, idle for want of work, and the rest, drawing (its *_hist).
    uint64_t cpu_wait_ns, cpu_waits, park_ns, idle_ns, frame_park_ns, frame_idle_ns, last_swap_ns;
    uint64_t frame_hist[VOODOO16_FRAME_BUCKETS], busy_hist[VOODOO16_BUSY_BUCKETS];
    // A triangle's pixels drawn by a span compiled for their mode, or by the generic one, and the
    // latter by mode (voodoo16_raster.c, the thread drawing the triangle; `missed` read only once
    // drawing is done; miss_last its row the last generic triangle added to).
    uint64_t table_pixels, generic_pixels;
    struct voodoo16_miss *missed;
    unsigned nmissed, capmissed, miss_last;
    // The CPU thread waiting on cv_settled for the render thread to empty the ring or park (under `mu`,
    // voodoo16.c's wait_settled()); last, in the struct's tail padding, so its size and old snapshots hold.
    int settling;
    pthread_cond_t cv_settled;
    uint64_t frame_end;                                 // when frame_seen's frame ends (catch_up()); 0 not worked out
};

// voodoo16.c: a write dos16_check --record-3d saved, replayed with no machine -- swaps at once. A
// record whose offset is VOODOO16_REC_STATE is followed by the chip's whole state, which a snapshot
// restored while recording wrote (the writes that made it are not in the file): voodoo16_replay_state()
// reads it into `v`, 0 or -1. Its layout is this build's struct, so a file replays on the build that
// wrote it.
#define VOODOO16_REC_STATE 0xFE000000u
void voodoo16_replay(struct voodoo16 *v, uint32_t off, uint32_t data, uint32_t mask);
int voodoo16_replay_state(struct voodoo16 *v, FILE *f, uint32_t size);

// A pixel mode: the five registers a span is compiled for (voodoo16_modes.h), textureMode 0 untextured.
struct voodoo16_mode { uint32_t fbzmode, fbzcp, alphamode, fogmode, texmode; };
struct voodoo16_miss { struct voodoo16_mode mode; uint64_t pixels; };

// voodoo16_raster.c
extern int voodoo16_generic_only;                      // every triangle through the generic span (A/B runs)
unsigned voodoo16_modes(const struct voodoo16_mode **keys);   // the compiled modes: their count, keys in *keys
struct voodoo16 *voodoo16_chip_new(void);              // the chip at power-on, its memory zeroed; NULL no memory
void voodoo16_chip_free(struct voodoo16 *v);
// The modes no span is compiled for, once drawing is done: sorted, most pixels first; a mode as a line
// of voodoo16_modes.h; and all of them so, with a heading, for program `exe` (a path).
void voodoo16_sort_missed(struct voodoo16 *v);
void voodoo16_mode_line(const struct voodoo16_mode *m, const char *name, char *out, size_t cap);
void voodoo16_write_missed(struct voodoo16 *v, const char *exe, FILE *f);
int voodoo16_split_start(struct voodoo16 *v);          // a helper thread for big triangles' rows; 0, or -1
void voodoo16_split_stop(struct voodoo16 *v);
void voodoo16_recompute_memory(struct voodoo16 *v);    // fbiInit1/2's buffer layout
uint16_t *voodoo16_buffer(struct voodoo16 *v, int which);   // 0 front, 1 back, 2 depth: NULL when absent
// A write to an FBI register that draws or feeds drawing (the triangle's parameters, its command,
// fastfillCMD, nopCMD, the fog table, the colour and mode registers): 1 taken, 0 not one of those.
int voodoo16_render_write(struct voodoo16 *v, unsigned chips, unsigned r, uint32_t data);
// The pixel pipeline from an LFB write with lfbMode bit 8: pixel (x, y) of `dest` and `depth`'s rows
// (scry's), its colour as ARGB and its depth.
void voodoo16_lfb_pixel(struct voodoo16 *v, uint16_t *dest, uint16_t *depth, int x, int y, uint32_t argb,
                        uint16_t z);
// A raw LFB pixel, dithered as fbzMode asks, at (x, scry).
uint16_t voodoo16_dither(uint32_t fbzmode, int x, int y, int r, int g, int b);

// voodoo16_tmu.c
int voodoo16_tmu_init(struct voodoo16_tmu *t);         // 0, or -1 no memory
void voodoo16_tmu_write(struct voodoo16_tmu *t, unsigned r, uint32_t data);   // a 0x300-block register
// A download: `off` in the 8 MB texture space, `mask` the bytes of `data` the store wrote.
void voodoo16_texture_write(struct voodoo16 *v, uint32_t off, uint32_t data, uint32_t mask);
const struct voodoo16_tex *voodoo16_tmu_texture(struct voodoo16_tmu *t);       // recomputed if stale
int32_t voodoo16_lodbase(int64_t dsdx, int64_t dsdy, int64_t dtdx, int64_t dtdy);
// voodoo16_fetch.h: the texel fetch and texture combine, inline.
extern const uint8_t voodoo16_dither4[16];

#endif
