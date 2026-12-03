#ifndef ULIB_UCHARSET_H
#define ULIB_UCHARSET_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Latin-1 (ISO 8859-1) and Windows-1252 to and from UTF-8, for a protocol
// or format older than UTF-8 meeting SaunaOS's text: RFB's cut text, an
// ID3v1 tag, a Windows program's ANSI text. Also code page 437, the IBM
// PC's, a character at a time: what a DOS program types and shows.
//
// Both write NOTHING past `cap` and always terminate (a `cap` of 0 writes
// nothing at all); both return the bytes written without the NUL, or -1
// when the whole result would not fit -- the formatter rule: a result
// that does not fit is not cut short, it is refused.

// Every Latin-1 byte is one code point, so this never fails for want of
// a character: at most 2 bytes out per byte in.
long ucharset_latin1_to_utf8(char *dst, size_t cap, const char *src, size_t n);

// A code point above U+00FF has no Latin-1 byte and becomes `repl`; so
// does a malformed sequence (a stray continuation byte, a truncated or
// overlong one), byte by byte as it is skipped. A NUL in either form is
// dropped, since the result is a C string.
long ucharset_utf8_to_latin1(char *dst, size_t cap, const char *src, size_t n, char repl);

// Windows-1252: Latin-1 but for 0x80-0x9F, which hold the euro sign,
// curly quotes and dashes (up to 3 UTF-8 bytes each) where Latin-1 has
// controls. Its five undefined bytes, and a code point it has no byte
// for, become `repl`.
long ucharset_cp1252_to_utf8(char *dst, size_t cap, const char *src, size_t n, char repl);
long ucharset_utf8_to_cp1252(char *dst, size_t cap, const char *src, size_t n, char repl);

// ONE code point's Windows-1252 byte, or -1 when it has none -- for a
// typed key, which is a code point rather than a string.
int ucharset_cp1252_byte(unsigned cp);

// Code page 437: a byte's code point (0x00-0x7F themselves, the control
// range as ASCII's), and one code point's byte, or -1 when 437 has none.
unsigned ucharset_cp437_cp(unsigned char b);
int ucharset_cp437_byte(unsigned cp);

#ifdef __cplusplus
}
#endif

#endif
