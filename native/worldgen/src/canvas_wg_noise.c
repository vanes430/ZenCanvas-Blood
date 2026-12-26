/*
 * Thin C ABI wrapper around the Calx-compiled NormalNoise kernel (calx/noise.calx).
 * Calx static libraries need calx_init() before the first exported call.
 */
#include "canvas_wg_abi.h"
#include "libwg_noise_calx.h"

__attribute__((constructor))
static void cs_wg_noise_init(void) {
    calx_init();
}

__attribute__((destructor))
static void cs_wg_noise_shutdown(void) {
    calx_shutdown();
}

uint32_t cs_wg_abi_version(void) {
    return CS_WG_ABI_VERSION;
}

double cs_wg_normal_noise_get(const uint8_t *desc, double x, double y, double z) {
    return cw_normal_noise_get(desc, x, y, z);
}

int cs_wg_normal_noise_grid(const uint8_t *desc,
                            double x0, double y0, double z0,
                            double dx, double dy, double dz,
                            uint32_t nx, uint32_t ny, uint32_t nz,
                            double *out) {
    return cw_normal_noise_grid(desc, x0, y0, z0, dx, dy, dz, nx, ny, nz, out);
}
