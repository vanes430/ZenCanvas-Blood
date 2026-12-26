/*
 * canvas_wg_abi.h — minimal C ABI for ZenCanvas-Calx's native worldgen kernels.
 *
 * Each kernel lives in its own Calx module and shared library (e.g. libcanvas_wg_noise.so
 * for NormalNoise). Java calls these symbols through Panama FFM; the Java implementation
 * remains the fallback.
 */
#ifndef CANVAS_WG_ABI_H
#define CANVAS_WG_ABI_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#define CS_WG_EXPORT __declspec(dllexport)
#else
#define CS_WG_EXPORT __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define CS_WG_ABI_VERSION 1u

CS_WG_EXPORT uint32_t cs_wg_abi_version(void);

/*
 * NormalNoise.getValue(x, y, z) for the descriptor described in calx/noise.calx.
 * desc must point to an 8-byte-aligned buffer of the layout documented there and stay
 * valid for the call. Reads are immutable; calls from multiple threads are safe.
 */
CS_WG_EXPORT double cs_wg_normal_noise_get(const uint8_t *desc, double x, double y, double z);

/*
 * Batch grid evaluation: out[iy*nx*nz + ix*nz + iz] = NormalNoise.getValue(
 * x0 + ix*dx, y0 + iy*dy, z0 + iz*dz). Returns 0 on success. One call fills a whole
 * NoiseChunk slice or cell, amortizing the Panama downcall.
 */
CS_WG_EXPORT int cs_wg_normal_noise_grid(const uint8_t *desc,
                                         double x0, double y0, double z0,
                                         double dx, double dy, double dz,
                                         uint32_t nx, uint32_t ny, uint32_t nz,
                                         double *out);

#ifdef __cplusplus
}
#endif

#endif /* CANVAS_WG_ABI_H */
