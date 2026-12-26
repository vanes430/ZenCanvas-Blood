/*
 * canvas_stream_abi.h — minimal C ABI for ZenCanvas-Calx's native zlib (deflate) codec.
 *
 * Only RegionFileVersion's default "deflate" stream is bound here: zlib-wrapped
 * deflate through the libdeflate-derived codec in vendor/calx_zlib.c.  The Java side
 * calls these three symbols through Panama FFM (java.lang.foreign).
 *
 * Layout/rule changes require bumping CS_ABI_VERSION.
 */
#ifndef CANVAS_STREAM_ABI_H
#define CANVAS_STREAM_ABI_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#define CS_EXPORT __declspec(dllexport)
#else
#define CS_EXPORT __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define CS_ABI_VERSION 1u

enum cs_status {
    CS_OK              =  0,
    CS_ERR_INVALID_ARG = -1,
    CS_ERR_CORRUPT     = -3,
    CS_ERR_TRUNCATED   = -4,
    CS_ERR_CHECKSUM    = -5,
    CS_ERR_DICTIONARY  = -6,
    CS_ERR_TOO_LARGE   = -7,
    CS_ERR_INTERNAL    = -8
};

CS_EXPORT uint32_t cs_abi_version(void);

/* Worst-case compressed size for n input bytes, as cx_deflate_bound(n, zlib). */
CS_EXPORT size_t cs_zlib_bound(size_t n);

/*
 * Deflates in[0..in_len) into out[0..out_cap) as zlib at level 0..9.
 * On CS_OK, *out_len is the number of bytes written.  Returns CS_ERR_TOO_LARGE when
 * out_cap is smaller than cs_zlib_bound(in_len), CS_ERR_INVALID_ARG for a bad level or
 * input >= 4 GiB.
 */
CS_EXPORT int cs_zlib_deflate(int level,
                              const uint8_t *in, size_t in_len,
                              uint8_t *out, size_t out_cap, size_t *out_len);

/*
 * Inflates one zlib stream from in[0..in_len) into out[0..out_cap), producing at most
 * `limit` bytes.  Bytes past the end of the stream are ignored, as Java's Inflater does.
 * On CS_OK, *out_len is the number of bytes produced.
 * Returns CS_ERR_TOO_LARGE if the stream is not finished within min(out_cap, limit) bytes,
 * CS_ERR_CORRUPT / CS_ERR_TRUNCATED / CS_ERR_CHECKSUM / CS_ERR_DICTIONARY for stream errors.
 */
CS_EXPORT int cs_zlib_inflate(const uint8_t *in, size_t in_len,
                              uint8_t *out, size_t out_cap, size_t *out_len,
                              size_t limit);

#ifdef __cplusplus
}
#endif

#endif /* CANVAS_STREAM_ABI_H */
