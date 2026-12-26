/*
 * Native double-precision Minecraft 26.1.2 noise & density-slice tape evaluator for
 * libcanvas_stream.
 *
 * Bit-exact ports of the applied Java sources:
 *   - ImprovedNoise (FLAT_SIMPLEX_GRAD, sampleAndLerp, 1.0E-7F y-fudge)
 *   - PerlinNoise (getValue, wrap, getOctaveNoise)
 *   - NormalNoise (1.0181268882175227 input factor, valueFactor)
 *   - BlendedNoise (reverse octave indexing, mainSmear, isMax/isMin, clampedLerp)
 *   - Mth helpers and the DensityFunctions tape ops documented in canvas_stream_abi.h
 *
 * Build flags in native/build.sh disable fast-math, FMA contraction and vectorization
 * for this translation unit. Evaluation and batch helpers never allocate.
 */
#include "canvas_stream_abi.h"

#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ---- small binary reader (little-endian, bounds checked) ---- */

typedef struct {
    const uint8_t *data;
    size_t len;
    size_t pos;
} cs_reader;

static int rd_u8(cs_reader *r, uint8_t *out) {
    if (r->len - r->pos < 1u) return 0;
    *out = r->data[r->pos++];
    return 1;
}

static int rd_u32(cs_reader *r, uint32_t *out) {
    if (r->len - r->pos < 4u) return 0;
    const uint8_t *p = r->data + r->pos;
    *out = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    r->pos += 4u;
    return 1;
}

static int rd_i32(cs_reader *r, int32_t *out) {
    uint32_t v;
    if (!rd_u32(r, &v)) return 0;
    *out = (int32_t)v;
    return 1;
}

static int rd_f64(cs_reader *r, double *out) {
    if (r->len - r->pos < 8u) return 0;
    const uint8_t *p = r->data + r->pos;
    uint64_t bits = 0;
    for (int i = 7; i >= 0; i--) bits = (bits << 8) | (uint64_t)p[i];
    r->pos += 8u;
    memcpy(out, &bits, sizeof(double));
    return 1;
}

/* ---- bank data structures ---- */

typedef struct {
    double xo, yo, zo;
    uint8_t p[256];
} cs_improved;

typedef struct {
    double lowest_freq_input_factor;
    double lowest_freq_value_factor;
    uint32_t octaves;
    double *amplitudes;
    uint8_t *has_noise;
    cs_improved *levels;
} cs_perlin;

typedef struct {
    double value_factor;
    cs_perlin first;
    cs_perlin second;
} cs_normal;

typedef struct {
    double xz_multiplier;
    double y_multiplier;
    double xz_factor;
    double y_factor;
    double smear_scale_multiplier;
    cs_perlin min_limit;
    cs_perlin max_limit;
    cs_perlin main;
} cs_blended;

typedef struct {
    uint32_t improved_count;
    uint32_t perlin_count;
    uint32_t normal_count;
    uint32_t blended_count;
    cs_improved *improved;
    cs_perlin *perlin;
    cs_normal *normal;
    cs_blended *blended;
} cs_bank;

static void perlin_free(cs_perlin *p) {
    free(p->amplitudes);
    free(p->has_noise);
    free(p->levels);
    p->amplitudes = NULL;
    p->has_noise = NULL;
    p->levels = NULL;
}

static void normal_free(cs_normal *n) {
    perlin_free(&n->first);
    perlin_free(&n->second);
}

static void blended_free(cs_blended *b) {
    perlin_free(&b->min_limit);
    perlin_free(&b->max_limit);
    perlin_free(&b->main);
}

static void bank_free(cs_bank *bank) {
    if (!bank) return;
    if (bank->improved) {
        free(bank->improved);
    }
    if (bank->perlin) {
        for (uint32_t i = 0; i < bank->perlin_count; i++) perlin_free(&bank->perlin[i]);
        free(bank->perlin);
    }
    if (bank->normal) {
        for (uint32_t i = 0; i < bank->normal_count; i++) normal_free(&bank->normal[i]);
        free(bank->normal);
    }
    if (bank->blended) {
        for (uint32_t i = 0; i < bank->blended_count; i++) blended_free(&bank->blended[i]);
        free(bank->blended);
    }
    free(bank);
}

static int parse_improved(cs_reader *r, cs_improved *out) {
    if (!rd_f64(r, &out->xo) || !rd_f64(r, &out->yo) || !rd_f64(r, &out->zo)) return 0;
    if (r->len - r->pos < 256u) return 0;
    memcpy(out->p, r->data + r->pos, 256u);
    r->pos += 256u;
    return 1;
}

static int parse_perlin(cs_reader *r, cs_perlin *out, uint32_t min_octaves) {
    memset(out, 0, sizeof(*out));
    if (!rd_f64(r, &out->lowest_freq_input_factor)) return 0;
    if (!rd_f64(r, &out->lowest_freq_value_factor)) return 0;
    uint32_t octaves;
    if (!rd_u32(r, &octaves)) return 0;
    out->octaves = octaves;
    if (octaves < min_octaves) return 0;
    if (octaves > 0u) {
        /* Every octave needs at least 8 (amplitude) + 1 (hasNoise) bytes. */
        if ((uint64_t)octaves > (uint64_t)(r->len - r->pos) / 9u) return 0;
#if SIZE_MAX < UINT64_MAX
        if ((uint64_t)octaves > (uint64_t)(SIZE_MAX / sizeof(double))) return 0;
        if ((uint64_t)octaves > (uint64_t)(SIZE_MAX / sizeof(cs_improved))) return 0;
#endif
        out->amplitudes = (double *)malloc((size_t)octaves * sizeof(double));
        out->has_noise = (uint8_t *)malloc((size_t)octaves);
        out->levels = (cs_improved *)malloc((size_t)octaves * sizeof(cs_improved));
        if (!out->amplitudes || !out->has_noise || !out->levels) {
            perlin_free(out);
            return 0;
        }
    }
    for (uint32_t i = 0; i < octaves; i++) {
        if (!rd_f64(r, &out->amplitudes[i])) {
            perlin_free(out);
            return 0;
        }
        uint8_t has;
        if (!rd_u8(r, &has)) {
            perlin_free(out);
            return 0;
        }
        if (has > 1u) {
            perlin_free(out);
            return 0;
        }
        out->has_noise[i] = has;
        if (has != 0u && !parse_improved(r, &out->levels[i])) {
            perlin_free(out);
            return 0;
        }
    }
    return 1;
}

static int parse_normal(cs_reader *r, cs_normal *out) {
    memset(out, 0, sizeof(*out));
    if (!rd_f64(r, &out->value_factor)) return 0;
    if (!parse_perlin(r, &out->first, 0u)) {
        normal_free(out);
        return 0;
    }
    if (!parse_perlin(r, &out->second, 0u)) {
        normal_free(out);
        return 0;
    }
    return 1;
}

static int parse_blended(cs_reader *r, cs_blended *out) {
    memset(out, 0, sizeof(*out));
    double xz_scale, y_scale;
    if (!rd_f64(r, &xz_scale)) return 0;
    if (!rd_f64(r, &y_scale)) return 0;
    if (!rd_f64(r, &out->xz_factor)) return 0;
    if (!rd_f64(r, &out->y_factor)) return 0;
    if (!rd_f64(r, &out->smear_scale_multiplier)) return 0;
    out->xz_multiplier = 684.412 * xz_scale;
    out->y_multiplier = 684.412 * y_scale;
    if (!parse_perlin(r, &out->min_limit, 16u)) {
        blended_free(out);
        return 0;
    }
    if (!parse_perlin(r, &out->max_limit, 16u)) {
        blended_free(out);
        return 0;
    }
    if (!parse_perlin(r, &out->main, 8u)) {
        blended_free(out);
        return 0;
    }
    return 1;
}

uint32_t cs_noise_abi_version(void) {
    return CS_NOISE_ABI_VERSION;
}

uint64_t cs_noise_bank_create(const uint8_t *blob, size_t blob_len) {
    if (!blob || blob_len < 24u) return 0;
    cs_reader r;
    r.data = blob;
    r.len = blob_len;
    r.pos = 0;

    uint32_t magic, version, ic, pc, nc, bc;
    if (!rd_u32(&r, &magic) || !rd_u32(&r, &version) ||
        !rd_u32(&r, &ic) || !rd_u32(&r, &pc) || !rd_u32(&r, &nc) || !rd_u32(&r, &bc)) {
        return 0;
    }
    if (magic != CS_NOISE_BANK_MAGIC || version != CS_NOISE_BANK_VERSION) return 0;

    cs_bank *bank = (cs_bank *)calloc(1, sizeof(cs_bank));
    if (!bank) return 0;
    bank->improved_count = ic;
    bank->perlin_count = pc;
    bank->normal_count = nc;
    bank->blended_count = bc;

    if (ic > 0u) {
        if ((uint64_t)ic > (uint64_t)(r.len - r.pos) / 280u) goto fail;
#if SIZE_MAX < UINT64_MAX
        if ((uint64_t)ic > (uint64_t)(SIZE_MAX / sizeof(cs_improved))) goto fail;
#endif
        bank->improved = (cs_improved *)calloc((size_t)ic, sizeof(cs_improved));
        if (!bank->improved) goto fail;
    }
    for (uint32_t i = 0; i < ic; i++) {
        if (!parse_improved(&r, &bank->improved[i])) goto fail;
    }

    if (pc > 0u) {
        if ((uint64_t)pc > (uint64_t)(r.len - r.pos) / 20u) goto fail;
#if SIZE_MAX < UINT64_MAX
        if ((uint64_t)pc > (uint64_t)(SIZE_MAX / sizeof(cs_perlin))) goto fail;
#endif
        bank->perlin = (cs_perlin *)calloc((size_t)pc, sizeof(cs_perlin));
        if (!bank->perlin) goto fail;
    }
    for (uint32_t i = 0; i < pc; i++) {
        if (!parse_perlin(&r, &bank->perlin[i], 0u)) goto fail;
    }

    if (nc > 0u) {
        if ((uint64_t)nc > (uint64_t)(r.len - r.pos) / 48u) goto fail;
#if SIZE_MAX < UINT64_MAX
        if ((uint64_t)nc > (uint64_t)(SIZE_MAX / sizeof(cs_normal))) goto fail;
#endif
        bank->normal = (cs_normal *)calloc((size_t)nc, sizeof(cs_normal));
        if (!bank->normal) goto fail;
    }
    for (uint32_t i = 0; i < nc; i++) {
        if (!parse_normal(&r, &bank->normal[i])) goto fail;
    }

    if (bc > 0u) {
        if ((uint64_t)bc > (uint64_t)(r.len - r.pos) / 100u) goto fail;
#if SIZE_MAX < UINT64_MAX
        if ((uint64_t)bc > (uint64_t)(SIZE_MAX / sizeof(cs_blended))) goto fail;
#endif
        bank->blended = (cs_blended *)calloc((size_t)bc, sizeof(cs_blended));
        if (!bank->blended) goto fail;
    }
    for (uint32_t i = 0; i < bc; i++) {
        if (!parse_blended(&r, &bank->blended[i])) goto fail;
    }

    if (r.pos != r.len) goto fail;
    return (uint64_t)(uintptr_t)bank;

fail:
    bank_free(bank);
    return 0;
}

void cs_noise_bank_destroy(uint64_t bank_handle) {
    if (bank_handle == 0u) return;
    bank_free((cs_bank *)(uintptr_t)bank_handle);
}

/* ---- tape program data structures ---- */

typedef struct {
    uint8_t op;
    uint8_t sub;
    uint16_t pad;
    uint32_t a, b, c;
    int32_t i0, i1;
    double d0, d1;
} cs_node;

typedef struct {
    uint32_t node_count;
    uint32_t output;
    cs_node *nodes;
    size_t scratch_bytes;
} cs_program;

uint64_t cs_wg_program_create(const uint8_t *blob, size_t blob_len) {
    if (!blob || blob_len < 16u) return 0;
    cs_reader r;
    r.data = blob;
    r.len = blob_len;
    r.pos = 0;

    uint32_t magic, version, node_count, output;
    if (!rd_u32(&r, &magic) || !rd_u32(&r, &version) ||
        !rd_u32(&r, &node_count) || !rd_u32(&r, &output)) {
        return 0;
    }
    if (magic != CS_WG_PROGRAM_MAGIC || version != CS_WG_PROGRAM_VERSION) return 0;
    if (node_count == 0u || output >= node_count) return 0;
    if ((uint64_t)node_count > (uint64_t)(r.len - r.pos)) return 0; /* >= 1 byte per node */
#if SIZE_MAX < UINT64_MAX
    if ((uint64_t)node_count > (uint64_t)(SIZE_MAX / sizeof(cs_node))) return 0;
#endif

    cs_program *prog = (cs_program *)calloc(1, sizeof(cs_program));
    if (!prog) return 0;
    prog->node_count = node_count;
    prog->output = output;
    prog->nodes = (cs_node *)calloc((size_t)node_count, sizeof(cs_node));
    if (!prog->nodes) {
        free(prog);
        return 0;
    }

    for (uint32_t i = 0; i < node_count; i++) {
        cs_node *nd = &prog->nodes[i];
        uint8_t op;
        if (!rd_u8(&r, &op)) goto fail;
        nd->op = op;
        switch (op) {
            case CS_WG_OP_CONST:
                if (!rd_f64(&r, &nd->d0)) goto fail;
                break;
            case CS_WG_OP_Y_CLAMPED_GRADIENT:
                if (!rd_i32(&r, &nd->i0) || !rd_i32(&r, &nd->i1) ||
                    !rd_f64(&r, &nd->d0) || !rd_f64(&r, &nd->d1)) {
                    goto fail;
                }
                break;
            case CS_WG_OP_FLAT_CACHE:
                if (!rd_u32(&r, &nd->a)) goto fail;
                break;
            case CS_WG_OP_ADD:
            case CS_WG_OP_MUL:
            case CS_WG_OP_MIN:
            case CS_WG_OP_MAX:
                if (!rd_u32(&r, &nd->a) || !rd_u32(&r, &nd->b)) goto fail;
                if (nd->a >= i || nd->b >= i) goto fail;
                break;
            case CS_WG_OP_MUL_IMM:
            case CS_WG_OP_ADD_IMM:
                if (!rd_u32(&r, &nd->a) || !rd_f64(&r, &nd->d0)) goto fail;
                if (nd->a >= i) goto fail;
                break;
            case CS_WG_OP_CLAMP:
                if (!rd_u32(&r, &nd->a) || !rd_f64(&r, &nd->d0) || !rd_f64(&r, &nd->d1)) goto fail;
                if (nd->a >= i) goto fail;
                break;
            case CS_WG_OP_MAPPED:
                if (!rd_u32(&r, &nd->a) || !rd_u8(&r, &nd->sub)) goto fail;
                if (nd->a >= i || nd->sub > (uint8_t)CS_WG_MAP_SQUEEZE) goto fail;
                break;
            case CS_WG_OP_RANGE_CHOICE:
                if (!rd_u32(&r, &nd->a) || !rd_u32(&r, &nd->b) || !rd_u32(&r, &nd->c) ||
                    !rd_f64(&r, &nd->d0) || !rd_f64(&r, &nd->d1)) {
                    goto fail;
                }
                if (nd->a >= i || nd->b >= i || nd->c >= i) goto fail;
                break;
            case CS_WG_OP_NOISE:
                if (!rd_u32(&r, &nd->a) || !rd_f64(&r, &nd->d0) || !rd_f64(&r, &nd->d1)) goto fail;
                break;
            case CS_WG_OP_WEIRD_SCALED:
                if (!rd_u32(&r, &nd->a) || !rd_u32(&r, &nd->b) || !rd_u32(&r, &nd->c)) goto fail;
                if (nd->a >= i || nd->c > (uint32_t)CS_WG_RARITY_TYPE2) goto fail;
                break;
            case CS_WG_OP_BLENDED:
                if (!rd_u32(&r, &nd->a)) goto fail;
                break;
            default:
                goto fail;
        }
    }
    if (r.pos != r.len) goto fail;

    /* regs[node_count] + stamp[node_count] + stack[node_count], plus 8 alignment bytes. */
#if SIZE_MAX < UINT64_MAX
    if ((uint64_t)node_count > (uint64_t)((SIZE_MAX - 8u) / 16u)) goto fail;
#endif
    prog->scratch_bytes = (size_t)node_count * 16u + 8u;
    return (uint64_t)(uintptr_t)prog;

fail:
    free(prog->nodes);
    free(prog);
    return 0;
}

void cs_wg_program_destroy(uint64_t program_handle) {
    if (program_handle == 0u) return;
    cs_program *p = (cs_program *)(uintptr_t)program_handle;
    free(p->nodes);
    free(p);
}

size_t cs_wg_program_scratch_bytes(uint64_t program_handle) {
    if (program_handle == 0u) return 0;
    return ((const cs_program *)(uintptr_t)program_handle)->scratch_bytes;
}

/* ---- exact Java / MC double semantics ---- */

static double cs_java_min(double a, double b) {
    if (a != a) return a;
    if (b != b) return b;
    if (a == 0.0 && b == 0.0) {
        return (signbit(a) || signbit(b)) ? -0.0 : 0.0;
    }
    return a < b ? a : b;
}

static double cs_java_max(double a, double b) {
    if (a != a) return a;
    if (b != b) return b;
    if (a == 0.0 && b == 0.0) {
        return (signbit(a) && signbit(b)) ? -0.0 : 0.0;
    }
    return a > b ? a : b;
}

/* Java Mth.clamp(double value, double min, double max). */
static double cs_mth_clamp(double value, double min, double max) {
    return value < min ? min : cs_java_min(value, max);
}

/* Java Mth.lerp(double alpha, double p0, double p1). */
static double cs_mth_lerp(double alpha, double p0, double p1) {
    return p0 + alpha * (p1 - p0);
}

/* Java Mth.clampedLerp(double factor, double min, double max). */
static double cs_mth_clamped_lerp(double factor, double min, double max) {
    if (factor < 0.0) return min;
    return factor > 1.0 ? max : cs_mth_lerp(factor, min, max);
}

/* Java (int) double: NaN -> 0, saturating at INT_MIN/INT_MAX, else truncate. */
static int32_t cs_java_d2i(double v) {
    if (v != v) return 0;
    if (v >= 2147483647.0) return INT32_MAX;
    if (v <= -2147483648.0) return INT32_MIN;
    return (int32_t)v;
}

/* Java (long) double: NaN -> 0, saturating at LONG_MIN/LONG_MAX, else truncate. */
static int64_t cs_java_d2l(double v) {
    if (v != v) return 0;
    if (v >= 9223372036854775807.0) return INT64_MAX;
    if (v <= -9223372036854775808.0) return INT64_MIN;
    return (int64_t)v;
}

/* Java Mth.lfloor(double) = (long)Math.floor(v). */
static int64_t cs_lfloor(double v) {
    return cs_java_d2l(floor(v));
}

/* PerlinNoise.wrap(double). */
static double cs_wrap(double x) {
    const double scale = 3.3554432E7;
    return x - (double)cs_lfloor(x / scale + 0.5) * scale;
}

/* Arithmetic right shift by 2, matching Java int >> 2 (QuartPos.fromBlock). */
static int32_t cs_asr2(int32_t v) {
    uint32_t u = (uint32_t)v;
    uint32_t shifted = u >> 2;
    if ((u & 0x80000000u) != 0u) shifted |= 0xC0000000u;
    return (int32_t)shifted;
}

/* ---- ImprovedNoise ---- */

/* FLAT_SIMPLEX_GRAD from ImprovedNoise.java (16 * 4 doubles). */
static const double CS_FLAT_SIMPLEX_GRAD[64] = {
    1, 1, 0, 0,
    -1, 1, 0, 0,
    1, -1, 0, 0,
    -1, -1, 0, 0,
    1, 0, 1, 0,
    -1, 0, 1, 0,
    1, 0, -1, 0,
    -1, 0, -1, 0,
    0, 1, 1, 0,
    0, -1, 1, 0,
    0, 1, -1, 0,
    0, -1, -1, 0,
    1, 1, 0, 0,
    0, -1, 1, 0,
    -1, 1, 0, 0,
    0, -1, -1, 0
};

static double cs_sample_and_lerp(const cs_improved *n, int32_t x, int32_t y, int32_t z,
                                 double xr, double yr, double zr, double yrOriginal) {
    const uint32_t ux = (uint32_t)x;
    const uint32_t uy = (uint32_t)y;
    const uint32_t uz = (uint32_t)z;

    const int var0 = (int)(ux & 0xFFu);
    const int var1 = (int)((ux + 1u) & 0xFFu);
    const int var2 = (int)n->p[var0];
    const int var3 = (int)n->p[var1];
    const int var4 = (int)(((uint32_t)var2 + uy) & 0xFFu);
    const int var5 = (int)(((uint32_t)var3 + uy) & 0xFFu);
    const int var6 = (int)(((uint32_t)var2 + uy + 1u) & 0xFFu);
    const int var7 = (int)(((uint32_t)var3 + uy + 1u) & 0xFFu);
    const int var8 = (int)n->p[var4];
    const int var9 = (int)n->p[var5];
    const int var10 = (int)n->p[var6];
    const int var11 = (int)n->p[var7];

    const int var12 = (int)(((uint32_t)var8 + uz) & 0xFFu);
    const int var13 = (int)(((uint32_t)var9 + uz) & 0xFFu);
    const int var14 = (int)(((uint32_t)var10 + uz) & 0xFFu);
    const int var15 = (int)(((uint32_t)var11 + uz) & 0xFFu);
    const int var16 = (int)(((uint32_t)var8 + uz + 1u) & 0xFFu);
    const int var17 = (int)(((uint32_t)var9 + uz + 1u) & 0xFFu);
    const int var18 = (int)(((uint32_t)var10 + uz + 1u) & 0xFFu);
    const int var19 = (int)(((uint32_t)var11 + uz + 1u) & 0xFFu);
    const int var20 = ((int)(n->p[var12] & 15u)) << 2;
    const int var21 = ((int)(n->p[var13] & 15u)) << 2;
    const int var22 = ((int)(n->p[var14] & 15u)) << 2;
    const int var23 = ((int)(n->p[var15] & 15u)) << 2;
    const int var24 = ((int)(n->p[var16] & 15u)) << 2;
    const int var25 = ((int)(n->p[var17] & 15u)) << 2;
    const int var26 = ((int)(n->p[var18] & 15u)) << 2;
    const int var27 = ((int)(n->p[var19] & 15u)) << 2;

    const double var60 = xr - 1.0;
    const double var61 = yr - 1.0;
    const double var62 = zr - 1.0;
    const double *g = CS_FLAT_SIMPLEX_GRAD;
    const double var87 = g[var20] * xr + g[var20 + 1] * yr + g[var20 + 2] * zr;
    const double var88 = g[var21] * var60 + g[var21 + 1] * yr + g[var21 + 2] * zr;
    const double var89 = g[var22] * xr + g[var22 + 1] * var61 + g[var22 + 2] * zr;
    const double var90 = g[var23] * var60 + g[var23 + 1] * var61 + g[var23 + 2] * zr;
    const double var91 = g[var24] * xr + g[var24 + 1] * yr + g[var24 + 2] * var62;
    const double var92 = g[var25] * var60 + g[var25 + 1] * yr + g[var25 + 2] * var62;
    const double var93 = g[var26] * xr + g[var26 + 1] * var61 + g[var26 + 2] * var62;
    const double var94 = g[var27] * var60 + g[var27 + 1] * var61 + g[var27 + 2] * var62;

    const double var95 = xr * 6.0 - 15.0;
    const double var96 = yrOriginal * 6.0 - 15.0;
    const double var97 = zr * 6.0 - 15.0;
    const double var98 = xr * var95 + 10.0;
    const double var99 = yrOriginal * var96 + 10.0;
    const double var100 = zr * var97 + 10.0;
    const double var101 = xr * xr * xr * var98;
    const double var102 = yrOriginal * yrOriginal * yrOriginal * var99;
    const double var103 = zr * zr * zr * var100;

    const double var113 = var87 + var101 * (var88 - var87);
    const double var114 = var93 + var101 * (var94 - var93);
    const double var115 = var91 + var101 * (var92 - var91);
    const double var116 = var89 + var101 * (var90 - var89);
    const double var117 = var114 - var115;
    const double var118 = var102 * (var116 - var113);
    const double var119 = var102 * var117;
    const double var120 = var113 + var118;
    const double var121 = var115 + var119;
    return var120 + (var103 * (var121 - var120));
}

static double cs_improved_noise(const cs_improved *n, double _x, double _y, double _z,
                                double yScale, double yFudge) {
    const double x = _x + n->xo;
    const double y = _y + n->yo;
    const double z = _z + n->zo;
    const double xf = floor(x);
    const double yf = floor(y);
    const double zf = floor(z);
    const double xr = x - xf;
    const double yr = y - yf;
    const double zr = z - zf;
    double yrFudge;
    if (yScale != 0.0) {
        double fudgeLimit;
        if (yFudge >= 0.0 && yFudge < yr) {
            fudgeLimit = yFudge;
        } else {
            fudgeLimit = yr;
        }
        yrFudge = floor(fudgeLimit / yScale + (double)1.0E-7F) * yScale;
    } else {
        yrFudge = 0.0;
    }
    return cs_sample_and_lerp(n, cs_java_d2i(xf), cs_java_d2i(yf), cs_java_d2i(zf),
                              xr, yr - yrFudge, zr, yr);
}

/* ---- PerlinNoise ---- */

static double cs_perlin_get_value(const cs_perlin *p, double x, double y, double z) {
    double d = 0.0;
    double factor = p->lowest_freq_input_factor;
    double valueFactor = p->lowest_freq_value_factor;

    for (uint32_t octave = 0; octave < p->octaves; ++octave) {
        if (p->has_noise[octave] != 0u) {
            const cs_improved *level = &p->levels[octave];
            const double g = cs_improved_noise(level,
                                               cs_wrap(x * factor),
                                               cs_wrap(y * factor),
                                               cs_wrap(z * factor),
                                               0.0, 0.0);
            d += p->amplitudes[octave] * g * valueFactor;
        }
        factor *= 2.0;
        valueFactor /= 2.0;
    }
    return d;
}

/* PerlinNoise.getOctaveNoise(i): reverse-indexed; NULL when absent. */
static const cs_improved *cs_perlin_get_octave_noise(const cs_perlin *p, uint32_t i) {
    if (i >= p->octaves) return NULL;
    const uint32_t idx = p->octaves - 1u - i;
    if (p->has_noise[idx] == 0u) return NULL;
    return &p->levels[idx];
}

/* ---- NormalNoise ---- */

static double cs_normal_get_value(const cs_normal *n, double x, double y, double z) {
    const double x2 = x * 1.0181268882175227;
    const double y2 = y * 1.0181268882175227;
    const double z2 = z * 1.0181268882175227;
    const double first = cs_perlin_get_value(&n->first, x, y, z);
    const double second = cs_perlin_get_value(&n->second, x2, y2, z2);
    return (first + second) * n->value_factor;
}

/* ---- BlendedNoise ---- */

static double cs_blended_compute(const cs_blended *b, double blockX, double blockY, double blockZ) {
    const double limitX = blockX * b->xz_multiplier;
    const double limitY = blockY * b->y_multiplier;
    const double limitZ = blockZ * b->xz_multiplier;
    const double mainX = limitX / b->xz_factor;
    const double mainY = limitY / b->y_factor;
    const double mainZ = limitZ / b->xz_factor;
    const double limitSmear = b->y_multiplier * b->smear_scale_multiplier;
    const double mainSmear = limitSmear / b->y_factor;
    double blendMin = 0.0;
    double blendMax = 0.0;
    double mainNoiseValue = 0.0;
    double pow = 1.0;

    for (uint32_t i = 0; i < 8u; i++) {
        const cs_improved *noise = cs_perlin_get_octave_noise(&b->main, i);
        if (noise != NULL) {
            const double value = cs_improved_noise(noise,
                                                   cs_wrap(mainX * pow),
                                                   cs_wrap(mainY * pow),
                                                   cs_wrap(mainZ * pow),
                                                   mainSmear * pow,
                                                   mainY * pow);
            mainNoiseValue += value / pow;
        }
        pow /= 2.0;
    }

    const double factor = (mainNoiseValue / 10.0 + 1.0) / 2.0;
    const int isMax = factor >= 1.0;
    const int isMin = factor <= 0.0;
    pow = 1.0;

    for (uint32_t i = 0; i < 16u; i++) {
        const double wx = cs_wrap(limitX * pow);
        const double wy = cs_wrap(limitY * pow);
        const double wz = cs_wrap(limitZ * pow);
        const double yScalePow = limitSmear * pow;
        const double yFudgePow = limitY * pow;
        if (!isMax) {
            const cs_improved *minNoise = cs_perlin_get_octave_noise(&b->min_limit, i);
            if (minNoise != NULL) {
                const double value = cs_improved_noise(minNoise, wx, wy, wz, yScalePow, yFudgePow);
                blendMin += value / pow;
            }
        }
        if (!isMin) {
            const cs_improved *maxNoise = cs_perlin_get_octave_noise(&b->max_limit, i);
            if (maxNoise != NULL) {
                const double value = cs_improved_noise(maxNoise, wx, wy, wz, yScalePow, yFudgePow);
                blendMax += value / pow;
            }
        }
        pow /= 2.0;
    }

    return cs_mth_clamped_lerp(factor, blendMin / 512.0, blendMax / 512.0) / 128.0;
}

/* ---- tape ops ---- */

static double cs_y_clamped_gradient(int32_t fromY, int32_t toY,
                                    double fromValue, double toValue, int32_t blockY) {
    const double value = (double)blockY;
    const double fromMin = (double)fromY;
    const double fromMax = (double)toY;
    const double factor = (value - fromMin) / (fromMax - fromMin);
    return cs_mth_clamped_lerp(factor, fromValue, toValue);
}

static double cs_mapped_transform(uint8_t type, double input) {
    switch (type) {
        case CS_WG_MAP_ABS:
            return fabs(input);
        case CS_WG_MAP_SQUARE:
            return input * input;
        case CS_WG_MAP_CUBE:
            return input * input * input;
        case CS_WG_MAP_HALF_NEGATIVE:
            return input > 0.0 ? input : input * 0.5;
        case CS_WG_MAP_QUARTER_NEGATIVE:
            return input > 0.0 ? input : input * 0.25;
        case CS_WG_MAP_INVERT:
            return 1.0 / input;
        case CS_WG_MAP_SQUEEZE: {
            const double c = cs_mth_clamp(input, -1.0, 1.0);
            return c / 2.0 - c * c * c / 24.0;
        }
        default:
            return 0.0;
    }
}

static double cs_rarity(uint32_t rarityType, double rarityFactor) {
    if (rarityType == (uint32_t)CS_WG_RARITY_TYPE1) {
        /* QuantizedSpaghettiRarity.getSpaghettiRarity3D */
        if (rarityFactor < -0.5) return 0.75;
        if (rarityFactor < 0.0) return 1.0;
        return rarityFactor < 0.5 ? 1.5 : 2.0;
    } else {
        /* QuantizedSpaghettiRarity.getSphaghettiRarity2D */
        if (rarityFactor < -0.75) return 0.5;
        if (rarityFactor < -0.5) return 0.75;
        if (rarityFactor < 0.5) return 1.0;
        return rarityFactor < 0.75 ? 2.0 : 3.0;
    }
}

typedef struct {
    const cs_bank *bank;
    const double *flat_caches;
    uint32_t flat_count;
    uint32_t flat_size;
    int64_t local_x;
    int64_t local_z;
    int32_t block_x;
    int32_t block_y;
    int32_t block_z;
    uint32_t gen;
    int err;
} cs_eval_ctx;

static double cs_eval_flat_cache(cs_eval_ctx *ctx, uint32_t flatIdx) {
    if (!ctx->flat_caches || ctx->flat_count == 0u || ctx->flat_size == 0u) {
        ctx->err = CS_ERR_INVALID_ARG;
        return 0.0;
    }
    if (flatIdx >= ctx->flat_count) {
        ctx->err = CS_ERR_INVALID_ARG;
        return 0.0;
    }
    if (ctx->local_x < 0 || ctx->local_z < 0 ||
        ctx->local_x >= (int64_t)ctx->flat_size || ctx->local_z >= (int64_t)ctx->flat_size) {
        ctx->err = CS_ERR_INVALID_ARG;
        return 0.0;
    }
    const size_t fs = (size_t)ctx->flat_size;
    if (fs > SIZE_MAX / fs) {
        ctx->err = CS_ERR_TOO_LARGE;
        return 0.0;
    }
    const size_t plane = fs * fs;
    if ((size_t)flatIdx != 0u && plane > SIZE_MAX / (size_t)flatIdx) {
        ctx->err = CS_ERR_TOO_LARGE;
        return 0.0;
    }
    const size_t base = (size_t)flatIdx * plane;
    const size_t zoff = (size_t)ctx->local_z * fs;
    if (base > SIZE_MAX - zoff || base + zoff > SIZE_MAX - (size_t)ctx->local_x) {
        ctx->err = CS_ERR_TOO_LARGE;
        return 0.0;
    }
    return ctx->flat_caches[base + zoff + (size_t)ctx->local_x];
}

static double cs_eval_noise_node(cs_eval_ctx *ctx, const cs_node *nd) {
    if (nd->a >= ctx->bank->normal_count) {
        ctx->err = CS_ERR_NOT_FOUND;
        return 0.0;
    }
    const cs_normal *n = &ctx->bank->normal[nd->a];
    return cs_normal_get_value(n,
                               (double)ctx->block_x * nd->d0,
                               (double)ctx->block_y * nd->d1,
                               (double)ctx->block_z * nd->d0);
}

static double cs_eval_weird_scaled(cs_eval_ctx *ctx, const cs_node *nd, double input) {
    if (nd->b >= ctx->bank->normal_count) {
        ctx->err = CS_ERR_NOT_FOUND;
        return 0.0;
    }
    const cs_normal *n = &ctx->bank->normal[nd->b];
    const double rarity = cs_rarity(nd->c, input);
    const double v = cs_normal_get_value(n,
                                         (double)ctx->block_x / rarity,
                                         (double)ctx->block_y / rarity,
                                         (double)ctx->block_z / rarity);
    return rarity * fabs(v);
}

static double cs_eval_blended_node(cs_eval_ctx *ctx, const cs_node *nd) {
    if (nd->a >= ctx->bank->blended_count) {
        ctx->err = CS_ERR_NOT_FOUND;
        return 0.0;
    }
    return cs_blended_compute(&ctx->bank->blended[nd->a],
                              (double)ctx->block_x,
                              (double)ctx->block_y,
                              (double)ctx->block_z);
}

/*
 * Lazy, memoized per-Y evaluation of the post-order DAG. `stamp[i] == gen` marks a node
 * computed for the current Y point. Children are only pushed when demanded, so
 * RANGE_CHOICE's unchosen branch and MUL's skipped right operand are never evaluated.
 */
static double cs_eval_tape(const cs_program *prog, cs_eval_ctx *ctx,
                           double *regs, uint32_t *stamp, uint32_t *stack) {
    const cs_node *nodes = prog->nodes;
    const uint32_t gen = ctx->gen;
    uint32_t sp = 0;
    stack[sp++] = prog->output;

    while (sp > 0u) {
        const uint32_t i = stack[sp - 1u];
        if (stamp[i] == gen) {
            sp--;
            continue;
        }
        const cs_node *nd = &nodes[i];
        switch (nd->op) {
            case CS_WG_OP_CONST:
                regs[i] = nd->d0;
                stamp[i] = gen;
                sp--;
                break;
            case CS_WG_OP_Y_CLAMPED_GRADIENT:
                regs[i] = cs_y_clamped_gradient(nd->i0, nd->i1, nd->d0, nd->d1, ctx->block_y);
                stamp[i] = gen;
                sp--;
                break;
            case CS_WG_OP_FLAT_CACHE:
                regs[i] = cs_eval_flat_cache(ctx, nd->a);
                if (ctx->err != CS_OK) return 0.0;
                stamp[i] = gen;
                sp--;
                break;
            case CS_WG_OP_BLENDED:
                regs[i] = cs_eval_blended_node(ctx, nd);
                if (ctx->err != CS_OK) return 0.0;
                stamp[i] = gen;
                sp--;
                break;
            case CS_WG_OP_NOISE:
                regs[i] = cs_eval_noise_node(ctx, nd);
                if (ctx->err != CS_OK) return 0.0;
                stamp[i] = gen;
                sp--;
                break;
            case CS_WG_OP_ADD:
                if (stamp[nd->a] != gen) { stack[sp++] = nd->a; break; }
                if (stamp[nd->b] != gen) { stack[sp++] = nd->b; break; }
                regs[i] = regs[nd->a] + regs[nd->b];
                stamp[i] = gen;
                sp--;
                break;
            case CS_WG_OP_MUL:
                if (stamp[nd->a] != gen) { stack[sp++] = nd->a; break; }
                if (regs[nd->a] == 0.0) {
                    regs[i] = 0.0;
                    stamp[i] = gen;
                    sp--;
                    break;
                }
                if (stamp[nd->b] != gen) { stack[sp++] = nd->b; break; }
                regs[i] = regs[nd->a] * regs[nd->b];
                stamp[i] = gen;
                sp--;
                break;
            case CS_WG_OP_MIN:
                if (stamp[nd->a] != gen) { stack[sp++] = nd->a; break; }
                if (stamp[nd->b] != gen) { stack[sp++] = nd->b; break; }
                regs[i] = cs_java_min(regs[nd->a], regs[nd->b]);
                stamp[i] = gen;
                sp--;
                break;
            case CS_WG_OP_MAX:
                if (stamp[nd->a] != gen) { stack[sp++] = nd->a; break; }
                if (stamp[nd->b] != gen) { stack[sp++] = nd->b; break; }
                regs[i] = cs_java_max(regs[nd->a], regs[nd->b]);
                stamp[i] = gen;
                sp--;
                break;
            case CS_WG_OP_MUL_IMM:
                if (stamp[nd->a] != gen) { stack[sp++] = nd->a; break; }
                regs[i] = regs[nd->a] * nd->d0;
                stamp[i] = gen;
                sp--;
                break;
            case CS_WG_OP_ADD_IMM:
                if (stamp[nd->a] != gen) { stack[sp++] = nd->a; break; }
                regs[i] = regs[nd->a] + nd->d0;
                stamp[i] = gen;
                sp--;
                break;
            case CS_WG_OP_CLAMP:
                if (stamp[nd->a] != gen) { stack[sp++] = nd->a; break; }
                regs[i] = cs_mth_clamp(regs[nd->a], nd->d0, nd->d1);
                stamp[i] = gen;
                sp--;
                break;
            case CS_WG_OP_MAPPED:
                if (stamp[nd->a] != gen) { stack[sp++] = nd->a; break; }
                regs[i] = cs_mapped_transform(nd->sub, regs[nd->a]);
                stamp[i] = gen;
                sp--;
                break;
            case CS_WG_OP_RANGE_CHOICE: {
                if (stamp[nd->a] != gen) { stack[sp++] = nd->a; break; }
                const double v = regs[nd->a];
                const uint32_t branch = (v >= nd->d0 && v < nd->d1) ? nd->b : nd->c;
                if (stamp[branch] != gen) { stack[sp++] = branch; break; }
                regs[i] = regs[branch];
                stamp[i] = gen;
                sp--;
                break;
            }
            case CS_WG_OP_WEIRD_SCALED:
                if (stamp[nd->a] != gen) { stack[sp++] = nd->a; break; }
                regs[i] = cs_eval_weird_scaled(ctx, nd, regs[nd->a]);
                if (ctx->err != CS_OK) return 0.0;
                stamp[i] = gen;
                sp--;
                break;
            default:
                ctx->err = CS_ERR_CORRUPT;
                return 0.0;
        }
    }
    return regs[prog->output];
}

int cs_wg_slice_eval(uint64_t bank_handle, uint64_t program_handle,
                     const double *flatCaches, uint32_t flatCount, uint32_t flatSize,
                     int32_t firstNoiseX, int32_t firstNoiseZ,
                     int32_t blockX, int32_t blockZ,
                     int32_t y0, int32_t dy,
                     double *out, uint32_t n,
                     void *scratch, size_t scratchBytes) {
    if (bank_handle == 0u || program_handle == 0u) return CS_ERR_INVALID_ARG;
    const cs_bank *bank = (const cs_bank *)(uintptr_t)bank_handle;
    const cs_program *prog = (const cs_program *)(uintptr_t)program_handle;
    if (n == 0u) return CS_OK;
    if (!out) return CS_ERR_INVALID_ARG;
    if (flatCount > 0u && (!flatCaches || flatSize == 0u)) return CS_ERR_INVALID_ARG;
    if (!scratch || scratchBytes < prog->scratch_bytes) return CS_ERR_TOO_LARGE;

    const uintptr_t base = (uintptr_t)scratch;
    const uintptr_t aligned = (base + 7u) & ~(uintptr_t)7u;
    const size_t pad = (size_t)(aligned - base);
    const size_t need = (size_t)prog->node_count * 16u;
    if (pad > scratchBytes || scratchBytes - pad < need) return CS_ERR_TOO_LARGE;

    double *regs = (double *)aligned;
    uint32_t *stamp = (uint32_t *)(aligned + (size_t)prog->node_count * sizeof(double));
    uint32_t *stack = stamp + prog->node_count;
    memset(stamp, 0, (size_t)prog->node_count * sizeof(uint32_t));

    cs_eval_ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.bank = bank;
    ctx.flat_caches = flatCaches;
    ctx.flat_count = flatCount;
    ctx.flat_size = flatSize;
    ctx.block_x = blockX;
    ctx.block_z = blockZ;
    const int32_t quartX = cs_asr2(blockX);
    const int32_t quartZ = cs_asr2(blockZ);
    ctx.local_x = (int64_t)quartX - (int64_t)firstNoiseX;
    ctx.local_z = (int64_t)quartZ - (int64_t)firstNoiseZ;

    for (uint32_t yi = 0; yi < n; yi++) {
        ctx.block_y = (int32_t)((uint32_t)y0 + (uint32_t)yi * (uint32_t)dy);
        ctx.gen = yi + 1u;
        ctx.err = CS_OK;
        const double v = cs_eval_tape(prog, &ctx, regs, stamp, stack);
        if (ctx.err != CS_OK) return ctx.err;
        out[yi] = v;
    }
    return CS_OK;
}

/* ---- raw batch helpers ---- */

int cs_wg_improved_batch(uint64_t bank_handle, uint32_t id,
                         const double *x, const double *y, const double *z,
                         const double *yScale, const double *yFudge,
                         double *out, size_t n) {
    if (bank_handle == 0u) return CS_ERR_INVALID_ARG;
    const cs_bank *bank = (const cs_bank *)(uintptr_t)bank_handle;
    if (id >= bank->improved_count) return CS_ERR_NOT_FOUND;
    if (n == 0u) return CS_OK;
    if (!x || !y || !z || !yScale || !yFudge || !out) return CS_ERR_INVALID_ARG;
    const cs_improved *imp = &bank->improved[id];
    for (size_t i = 0; i < n; i++) {
        out[i] = cs_improved_noise(imp, x[i], y[i], z[i], yScale[i], yFudge[i]);
    }
    return CS_OK;
}

int cs_wg_perlin_batch(uint64_t bank_handle, uint32_t id,
                       const double *x, const double *y, const double *z,
                       double *out, size_t n) {
    if (bank_handle == 0u) return CS_ERR_INVALID_ARG;
    const cs_bank *bank = (const cs_bank *)(uintptr_t)bank_handle;
    if (id >= bank->perlin_count) return CS_ERR_NOT_FOUND;
    if (n == 0u) return CS_OK;
    if (!x || !y || !z || !out) return CS_ERR_INVALID_ARG;
    const cs_perlin *p = &bank->perlin[id];
    for (size_t i = 0; i < n; i++) {
        out[i] = cs_perlin_get_value(p, x[i], y[i], z[i]);
    }
    return CS_OK;
}

int cs_wg_normal_batch(uint64_t bank_handle, uint32_t id,
                       const double *x, const double *y, const double *z,
                       double *out, size_t n) {
    if (bank_handle == 0u) return CS_ERR_INVALID_ARG;
    const cs_bank *bank = (const cs_bank *)(uintptr_t)bank_handle;
    if (id >= bank->normal_count) return CS_ERR_NOT_FOUND;
    if (n == 0u) return CS_OK;
    if (!x || !y || !z || !out) return CS_ERR_INVALID_ARG;
    const cs_normal *normal = &bank->normal[id];
    for (size_t i = 0; i < n; i++) {
        out[i] = cs_normal_get_value(normal, x[i], y[i], z[i]);
    }
    return CS_OK;
}

int cs_wg_blended_batch(uint64_t bank_handle, uint32_t id,
                        const double *blockX, const double *blockY, const double *blockZ,
                        double *out, size_t n) {
    if (bank_handle == 0u) return CS_ERR_INVALID_ARG;
    const cs_bank *bank = (const cs_bank *)(uintptr_t)bank_handle;
    if (id >= bank->blended_count) return CS_ERR_NOT_FOUND;
    if (n == 0u) return CS_OK;
    if (!blockX || !blockY || !blockZ || !out) return CS_ERR_INVALID_ARG;
    const cs_blended *b = &bank->blended[id];
    for (size_t i = 0; i < n; i++) {
        out[i] = cs_blended_compute(b, blockX[i], blockY[i], blockZ[i]);
    }
    return CS_OK;
}
