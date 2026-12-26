/*
 * Shim from the stable canvas_stream ABI to Calx's std.zlib runtime (calx_zlib.c),
 * narrowed to zlib-wrapped deflate (RegionFileVersion id 2, server.properties default).
 *
 * The Calx runtime symbols have C linkage already; vendor/calx_zlib.c is compiled into
 * this shared library unchanged apart from the three tiny runtime hooks below.
 */
#include "canvas_stream_abi.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Calx runtime integer aliases (must match calx_rt.h). */
typedef uint8_t  cx_u8;
typedef uint32_t cx_u32;
typedef int32_t  cx_i32;
typedef size_t   cx_usize;
typedef _Bool    cx_bool;

/* Calx runtime hooks used by calx_zlib.c for inputs too large for its TLS deflate
 * buffers (> TLS_DEF_MAX) and, on Arm, for CPU feature detection. */
void *cx_alloc(cx_usize size) {
    return malloc(size);
}

void cx_free(void *p, cx_usize size) {
    (void) size;
    free(p);
}

cx_u32 cx_arm_features(void) {
    /* calx_zlib.c only calls this under __aarch64__; returning 0 keeps the portable
     * scalar path valid there, and the symbol is unused on x86-64. */
    return 0;
}

/* calx_zlib.c exports these through calx_rt.h's CX_FN declarations on ELF targets;
 * mirror the declarations here so the compiler checks the signatures. */
extern cx_u32 cx_deflate_bound(cx_usize n, cx_u32 format);
extern cx_usize cx_deflate(const cx_u8 *in, cx_usize n, cx_u32 format, cx_u32 level, cx_u8 *out);
extern void cx_inflate_start(cx_u8 *ctx, cx_u32 format, cx_usize start);
extern cx_i32 cx_inflate(cx_u8 *ctx, const cx_u8 *in, cx_usize n,
                         cx_u8 *out, cx_usize end, cx_bool final);
extern cx_usize cx_inflate_len(const cx_u8 *ctx);

/* CX_INFLATE_CTX in calx_rt.h; keep in sync (statically checked by calx_zlib.c). */
#define CX_INFLATE_CTX 31232u
#define INFLATE_ALIGN  16u

/* std.zlib Format.Zlib / F_ZLIB in calx_zlib.c. */
#define CX_FORMAT_ZLIB 0u

uint32_t cs_abi_version(void) {
    return CS_ABI_VERSION;
}

size_t cs_zlib_bound(size_t n) {
    return (size_t) cx_deflate_bound((cx_usize) n, CX_FORMAT_ZLIB);
}

int cs_zlib_deflate(int level,
                    const uint8_t *in, size_t in_len,
                    uint8_t *out, size_t out_cap, size_t *out_len) {
    if (out_len == NULL || level < 0 || level > 9) {
        return CS_ERR_INVALID_ARG;
    }
    if (in_len > 0xFFFFFFFFu) {
        return CS_ERR_INVALID_ARG;
    }
    if (in_len > 0 && (in == NULL || out == NULL)) {
        return CS_ERR_INVALID_ARG;
    }
    size_t need = (size_t) cx_deflate_bound((cx_usize) in_len, CX_FORMAT_ZLIB);
    if (out_cap < need) {
        return CS_ERR_TOO_LARGE;
    }
    /* Keep the call well-defined even for a zero-length input with null pointers. */
    static const cx_u8 empty = 0;
    const cx_u8 *src = in != NULL ? (const cx_u8 *) in : &empty;
    cx_usize wrote = cx_deflate(src, (cx_usize) in_len, CX_FORMAT_ZLIB, (cx_u32) level, (cx_u8 *) out);
    *out_len = (size_t) wrote;
    return CS_OK;
}

int cs_zlib_inflate(const uint8_t *in, size_t in_len,
                    uint8_t *out, size_t out_cap, size_t *out_len,
                    size_t limit) {
    if (out_len == NULL) {
        return CS_ERR_INVALID_ARG;
    }
    if (in_len > 0 && in == NULL) {
        return CS_ERR_INVALID_ARG;
    }
    if (out == NULL && out_cap > 0) {
        return CS_ERR_INVALID_ARG;
    }

    /* Aligned context, stack-allocated exactly like std.zlib's INFLATE_CTX list. */
    _Alignas(INFLATE_ALIGN) cx_u8 ctx[CX_INFLATE_CTX];
    cx_inflate_start(ctx, CX_FORMAT_ZLIB, 0);

    size_t end = out_cap < limit ? out_cap : limit;
    /* final=true tells the decoder there is no more room after `end`: hitting it is
     * TOO_LARGE.  When out_cap < limit the caller's buffer is the binding limit; the
     * decoder reports status 1 instead, which is also mapped to TOO_LARGE below. */
    cx_bool final = end == limit;
    cx_i32 status = cx_inflate(ctx, (const cx_u8 *) in, (cx_usize) in_len,
                               (cx_u8 *) out, (cx_usize) end, final);
    size_t produced = (size_t) cx_inflate_len(ctx);
    *out_len = produced;

    switch (status) {
        case 0: return CS_OK;
        case 1:
        case 2: return CS_ERR_TOO_LARGE;
        case -1: return CS_ERR_CORRUPT;
        case -2: return CS_ERR_TRUNCATED;
        case -3: return CS_ERR_CHECKSUM;
        case -4: return CS_ERR_DICTIONARY;
        default: return CS_ERR_INTERNAL;
    }
}
