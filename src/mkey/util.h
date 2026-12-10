#ifndef MKEYMSG_UTIL_H
#define MKEYMSG_UTIL_H

#include <stdint.h>
#include <stddef.h>

/* Global program name, set by main(), used by error messages. */
extern const char *progname;

/* fatal() and usage() exit(); marked noreturn so both the compiler and
 * static analyzers know every call ends the program there. */
void     fatal(const char *fmt, ...) __attribute__((noreturn));
void     usage(void) __attribute__((noreturn));
void    *xmalloc(size_t n);

/* Input parsing: hex and base64, auto-detected; @file reads a file. */
uint8_t *hex_decode(const char *s, size_t *lenp);
uint8_t *base64_decode(const char *s, size_t *lenp);
uint8_t *read_file(const char *path, size_t *lenp);
uint8_t *load_input(const char *arg, size_t *lenp);

/* Checksums and crypto needed by the backoffice codec. */
uint16_t crc16_modbus(const uint8_t *buf, size_t len);
uint32_t crc32_le(const uint8_t *buf, size_t len);
void     aes128_ecb(int enc, const uint8_t key[16], const uint8_t *in,
            uint8_t *out, size_t blocks);

/* Print helpers. */
void     hex_line(const char *label, const uint8_t *buf, size_t len);
void     hex_dump(const uint8_t *buf, size_t len);

#endif /* MKEYMSG_UTIL_H */
