/* libwg_noise_calx.h: the C functions of the Calx static library libwg_noise_calx, which `calx build --staticlib` made.
 * It's made again with the library, so edits to it don't last.
 *
 * The host calls calx_init() before anything else in the library, and calx_shutdown() after the
 * last call, once the threads the library started have stopped. In between, any thread can call
 * these functions, one the library started or one it didn't. A call before calx_init() or after
 * calx_shutdown() ends the process, saying so.
 *
 * A panic in the library doesn't end the process: the call it happened in returns, with the value
 * its `on_panic` gives or else 0, false or NULL, and the host hears of it through calx_on_panic()
 * and calx_panicked(). The library has stopped then, and every later call into it returns the
 * same way at once, until calx_shutdown() and calx_init() start it again.
 *
 * Link it on Windows with Visual Studio's linker, as Rust's MSVC target does, and the DLL C
 * runtime (/MD); it names the system libraries it needs itself. On Linux, add -lm -lpthread -ldl;
 * on macOS and iOS, nothing more. */
#ifndef CALX_LIBWG_NOISE_CALX_H
#define CALX_LIBWG_NOISE_CALX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Starts the library's runtime. Calling it again while it runs does nothing; after calx_shutdown(),
 * it starts it again. */
void calx_init(void);

/* Ends it: what the library printed is written out, and its threads still waiting on a queue are
 * woken and told it has stopped. It returns 101 if a panic had stopped the library. Otherwise a
 * debug build of the library checks that everything it allocated was freed, and returns 102 if
 * not, having said so; and it returns 0. */
int calx_shutdown(void);

/* A panic in the library: what went wrong, where, the Calx calls that led there, innermost first,
 * a line each, or "" if they can't be read, the @export_c function it happened in, or NULL
 * for one on a thread of the library's own, and the context std.panic's push_context gave the
 * thread, innermost first, a line each, as "while: entity 7 12\n", or "". */
typedef struct calx_panic {
    const char* message;  /* "index 3 is out of bounds for length 2" */
    const char* location; /* "core.calx:42:13", or the part of the runtime, such as "std.thread" */
    const char* trace;
    const char* function;
    const char* context;
} calx_panic;

/* Has `hook` called with `ctx` for each panic in the library from now on, on the thread that
 * panicked, before the call it happened in returns; the panic is only valid during the call.
 * Without a hook, or after calx_on_panic(NULL, NULL), a panic is written to standard error, as
 * a Calx program's is. It can be called before calx_init(), and lasts until it's called again. */
void calx_on_panic(void (*hook)(void* ctx, const calx_panic* panic), void* ctx);

/* The panic that stopped the library, or NULL if none has: valid until the next calx_init(). */
const calx_panic* calx_panicked(void);

/// Single-point NormalNoise.getValue, used by the Java parity tests and rare callers.
double cw_normal_noise_get(const uint8_t* desc, double x, double y, double z);

/// Batch grid: out[iy * nx * nz + ix * nz + iz] = NormalNoise.getValue(
/// x0 + ix*dx, y0 + iy*dy, z0 + iz*dz). One call per NoiseChunk slice or cell.
int32_t cw_normal_noise_grid(const uint8_t* desc, double x0, double y0, double z0, double dx, double dy, double dz, uint32_t nx, uint32_t ny, uint32_t nz, double* out);

#ifdef __cplusplus
}
#endif

#endif
