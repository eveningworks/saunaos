#ifndef ULIB_UCUE_H
#define ULIB_UCUE_H
// CUE sheets: a CD described as text beside the files holding its tracks --
// a raw data track (MODE1/2352) and the music, in one .bin/.img or a file
// a track (WAVE, MP3, FLAC, OGG). Parsed here, in ring 3; the kernel never
// reads one: it mounts the data track's FILE, told raw by its sync bytes
// (kernel/fs/iso9660.c). DOSBox's IMGMOUNT and cdrdao read the same
// sheets. A sheet is untrusted text: a line that makes no sense is skipped,
// a sheet with no track is refused.
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UCUE_FPS 75u            // frames (sectors) a second: the Red Book's
#define UCUE_FRAME_BYTES 2352u  // an audio frame: 588 stereo 16-bit samples

enum ucue_type { UCUE_BINARY, UCUE_MOTOROLA, UCUE_DECODED };   // DECODED: WAVE, MP3, FLAC, OGG...

struct ucue_file {
    char *path;                 // resolved beside the sheet, its case matched in the folder
    int type;                   // UCUE_*
};

struct ucue_track {
    int number;                 // as the sheet numbers it, 1-99
    int audio;                  // AUDIO; else a data track
    uint32_t sector;            // bytes a sector in its file: 2352, 2048, 2336
    int file;                   // its ucue.files[] index
    uint32_t index0, index1;    // frames into its file; index0 == index1 without an INDEX 00
    uint32_t pregap, postgap;   // frames of silence the file does not hold
};

struct ucue {
    struct ucue_file *files;
    int nfiles;
    struct ucue_track *tracks;
    int ntracks;
};

// 1 when `path` is named like a sheet (".cue", any case).
int ucue_is_cue(const char *path);

// Reads the sheet at `path`. 0, or -1 with errno (ENOEXEC: no track in it).
int ucue_read(const char *path, struct ucue *out);
void ucue_free(struct ucue *c);

// A path a disc image reader can open, malloc'd: a sheet's first data
// track's file (*sheet 1), or a copy of `path` when it is no sheet (*sheet
// 0). NULL with errno (ENOEXEC: no data track that starts its file) when a
// sheet names none or cannot be read.
char *ucue_data_file(const char *path, int *sheet);

// Its audio tracks.
int ucue_audio_tracks(const struct ucue *c);

#ifdef __cplusplus
}
#endif

#endif
