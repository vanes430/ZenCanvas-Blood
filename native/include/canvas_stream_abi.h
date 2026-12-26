/*
 * canvas_stream_abi.h — minimal C ABI for ZenCanvas-Calx's native stream layer:
 *   - zlib-wrapped deflate codec (RegionFileVersion id 2 / libdeflate-derived)
 *   - native Anvil region streaming (.mca + external .mcc)
 *
 * Java calls these symbols through Panama FFM (java.lang.foreign).
 * Layout/rule changes require bumping CS_ABI_VERSION / CS_REGION_ABI_VERSION.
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
    CS_ERR_IO          = -2,
    CS_ERR_CORRUPT     = -3,
    CS_ERR_TRUNCATED   = -4,
    CS_ERR_CHECKSUM    = -5,
    CS_ERR_DICTIONARY  = -6,
    CS_ERR_TOO_LARGE   = -7,
    CS_ERR_INTERNAL    = -8,
    CS_ERR_NOT_FOUND   = -9
};

/* ---- zlib codec ---- */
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

/* ---- Native region streaming (Anvil .mca + external .mcc) ---- */
#define CS_REGION_ABI_VERSION 1u

CS_EXPORT uint32_t cs_region_abi_version(void);

/* Returns an opaque handle, or 0 on failure. folder is the region directory. */
CS_EXPORT uint64_t cs_region_open(const char *path, const char *folder, int sync, int version_id);
CS_EXPORT int cs_region_close(uint64_t handle);

/*
 * Reads a chunk record. out receives the compressed payload (without the 5-byte
 * region header); out_version receives the compression id; out_external is 1 when
 * the payload came from the sibling .mcc file. Call with out == NULL / out_cap == 0
 * (or a small buffer) to learn the required size: CS_ERR_TOO_LARGE with *out_len set.
 * Returns CS_ERR_NOT_FOUND when the chunk is absent or empty.
 */
CS_EXPORT int cs_region_get(uint64_t handle, int32_t x, int32_t z,
                            uint8_t *out, size_t out_cap, size_t *out_len,
                            uint8_t *out_version, int *out_external);

/* Writes a full 5-byte+payload record; handles sector allocation, header, .mcc. */
CS_EXPORT int cs_region_put(uint64_t handle, int32_t x, int32_t z,
                            const uint8_t *data, size_t len);

CS_EXPORT int cs_region_clear(uint64_t handle, int32_t x, int32_t z);
CS_EXPORT int cs_region_has(uint64_t handle, int32_t x, int32_t z);
CS_EXPORT int cs_region_exists(uint64_t handle, int32_t x, int32_t z);
CS_EXPORT int cs_region_flush(uint64_t handle);

/* stat() without opening the region file; 1 if the path exists, 0 otherwise. */
CS_EXPORT int cs_region_file_exists(const char *path);

#ifdef __cplusplus
}
#endif

#endif /* CANVAS_STREAM_ABI_H */
