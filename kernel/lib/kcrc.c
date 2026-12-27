// See kcrc.h.
#include "kcrc.h"

// EIGHT BYTES A STEP ("slicing by 8", as zlib and Linux do): TABLE[k][b] is what byte `b` with `k` more bytes after it adds.
// A CRC is linear, so a byte's entry is the XOR of its bits' entries, and the eight constants of a row are the whole of
// it. Constants, not made at start: a panic record is checksummed with nothing else working.
#define BYTE(i, a, b, c, d, e, f, g, h)                                                                             \
    (((i) & 1 ? a : 0) ^ ((i) & 2 ? b : 0) ^ ((i) & 4 ? c : 0) ^ ((i) & 8 ? d : 0) ^ ((i) & 16 ? e : 0) ^           \
     ((i) & 32 ? f : 0) ^ ((i) & 64 ? g : 0) ^ ((i) & 128 ? h : 0))
#define BYTES4(i, ...) BYTE(i, __VA_ARGS__), BYTE((i) + 1, __VA_ARGS__), BYTE((i) + 2, __VA_ARGS__), BYTE((i) + 3, __VA_ARGS__)
#define BYTES16(i, ...) BYTES4(i, __VA_ARGS__), BYTES4((i) + 4, __VA_ARGS__), BYTES4((i) + 8, __VA_ARGS__), BYTES4((i) + 12, __VA_ARGS__)
#define BYTES64(i, ...) BYTES16(i, __VA_ARGS__), BYTES16((i) + 16, __VA_ARGS__), BYTES16((i) + 32, __VA_ARGS__), BYTES16((i) + 48, __VA_ARGS__)
#define BYTES(...) { BYTES64(0, __VA_ARGS__), BYTES64(64, __VA_ARGS__), BYTES64(128, __VA_ARGS__), BYTES64(192, __VA_ARGS__) }

static const uint32_t TABLE[8][256] = {
    BYTES(0x77073096u, 0xEE0E612Cu, 0x076DC419u, 0x0EDB8832u, 0x1DB71064u, 0x3B6E20C8u, 0x76DC4190u, 0xEDB88320u),
    BYTES(0x191B3141u, 0x32366282u, 0x646CC504u, 0xC8D98A08u, 0x4AC21251u, 0x958424A2u, 0xF0794F05u, 0x3B83984Bu),
    BYTES(0x01C26A37u, 0x0384D46Eu, 0x0709A8DCu, 0x0E1351B8u, 0x1C26A370u, 0x384D46E0u, 0x709A8DC0u, 0xE1351B80u),
    BYTES(0xB8BC6765u, 0xAA09C88Bu, 0x8F629757u, 0xC5B428EFu, 0x5019579Fu, 0xA032AF3Eu, 0x9B14583Du, 0xED59B63Bu),
    BYTES(0x3D6029B0u, 0x7AC05360u, 0xF580A6C0u, 0x30704BC1u, 0x60E09782u, 0xC1C12F04u, 0x58F35849u, 0xB1E6B092u),
    BYTES(0xCB5CD3A5u, 0x4DC8A10Bu, 0x9B914216u, 0xEC53826Du, 0x03D6029Bu, 0x07AC0536u, 0x0F580A6Cu, 0x1EB014D8u),
    BYTES(0xA6770BB4u, 0x979F1129u, 0xF44F2413u, 0x33EF4E67u, 0x67DE9CCEu, 0xCFBD399Cu, 0x440B7579u, 0x8816EAF2u),
    BYTES(0xCCAA009Eu, 0x4225077Du, 0x844A0EFAu, 0xD3E51BB5u, 0x7CBB312Bu, 0xF9766256u, 0x299DC2EDu, 0x533B85DAu),
};

uint32_t kcrc32_update(uint32_t crc, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    for (; len >= 8; p += 8, len -= 8) {
        uint32_t a = crc ^ ((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24);
        crc = TABLE[7][a & 0xFF] ^ TABLE[6][a >> 8 & 0xFF] ^ TABLE[5][a >> 16 & 0xFF] ^ TABLE[4][a >> 24] ^
              TABLE[3][p[4]] ^ TABLE[2][p[5]] ^ TABLE[1][p[6]] ^ TABLE[0][p[7]];
    }
    while (len--) crc = (crc >> 8) ^ TABLE[0][(crc ^ *p++) & 0xFF];
    return crc;
}

uint32_t kcrc32(const void *data, size_t len) {
    return KCRC32_FINAL(kcrc32_update(KCRC32_INIT, data, len));
}
