# Native worldgen kernels (Calx + Panama FFM)

Experimental, opt-in Calx kernels for ZenCanvas 26.1.2 worldgen. The current kernel is
**NormalNoise.getValue** (Perlin/ImprovedNoise, double-precision 26.1.2 math), split across:

- `calx/noise.calx` — Calx source (single-point + batch grid exports, one module = one domain).
- `include/canvas_wg_abi.h` — C ABI (`cs_wg_normal_noise_get`, `cs_wg_normal_noise_grid`).
- `src/canvas_wg_noise.c` — tiny C shim around the Calx static library.
- `prebuilt/linux-x64/libwg_noise_calx.{a,h}` — Calx-generated archive/header so CI without a
  Calx compiler can still build; `build.sh` rebuilds from `calx/noise.calx` when `calx` is on PATH.
- Java: `io.canvasmc.canvas.stream.worldgen.WorldgenNative`, wired into `NormalNoise`,
  `DensityFunctions.Noise.fillArray`, and `NoiseChunk` slice/cell contexts.

## Status: disabled by default

- `-Dcanvas.worldgen.native=off|auto|on` (default **off**)
- `-Dcanvas.worldgen.library=/path/to/libcanvas_wg_noise.so` overrides the bundled resource
- `-DCanvas.AggressiveChunkSystem=true` and `chunk-system.worker-threads: 10` are **not** part
  of this module; they are server benchmark settings.

## Benchmark findings (16 cores, Chunky radius 1000, seed -6392289070992839876)

| Config | Chunky total time | Avg CPS |
|---|---:|---:|
| ZenCanvas original (Java) | 0:00:49 | 329 |
| ZenCanvas-Calx + native zlib | 0:00:50 | 323 |
| + Calx NormalNoise single-point | 0:01:00 | 269 |
| + Calx NormalNoise batch grid | 0:01:01 | 264 |
| + option off (`-Dcanvas.worldgen.native=off`) | 0:00:47 | 343 |

Parity is bit-exact: `NormalNoiseParityTest` compares native single-point and batch-grid
outputs against Java for 8 seeds × 5 octave sets × 400 points, and 200k-call microbenchmark
shows native faster in isolation (248 ns single / 227 ns batch vs 349 ns Java for 5 octaves).
In the real server pipeline, however, replacing the JIT-inlined Java path with FFM calls plus
the `fillArray` hook slowed chunk generation, so the feature stays **opt-in** until a better
batch integration (e.g. density-graph evaluation in native) is implemented.

## License / provenance

Calx-derived kernel follows Calcite/Calx MIT conventions; `calx_zlib.c` vendored separately
under `native/vendor/` is MIT/libdeflate. Generated archive is from Calx runtime
`0.1.0-nightly.202612091416`.
