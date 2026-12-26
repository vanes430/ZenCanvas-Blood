# Native stream layer (Blood)

ZenCanvas-Blood's native streaming layer is written in **Blood** and built as one cdylib,
`libcanvas_stream` (`zencanvas.blood.native`), called from Java 25 through Panama FFM. It replaces
the earlier C implementation and exports the same `canvas_stream_abi.h` C ABI:

## 1. zlib deflate codec

`RegionFileVersion` id 2 (`"deflate"`, the default `region-file-compression`) uses the Blood
`std.compress.deflate` codec through `cs_abi_version` / `cs_zlib_bound` / `cs_zlib_deflate` /
`cs_zlib_inflate`. Gzip/none/LZ4 remain Java.

- `-Dcanvas.stream.native=auto|on|off` (default `auto`)
- `-Dcanvas.stream.deflateLevel=0..9` (default 6)
- 32 MiB inflate cap, JDK-compatible error mapping, automatic fallback to JDK streams.

Implementation: `src/zlib/{abi,bound,codec,raw,status}.blood`.

## 2. Native Anvil region streaming (`.mca` + external `.mcc`)

Implemented in Blood (`src/region/{abi,engine,io,types}.blood`) and exposed as
`cs_region_abi_version`, `cs_region_open/close/flush/get/put/clear/has/exists`,
`cs_region_file_exists`.

When enabled, `RegionFile` and `RegionFileStorage` delegate all region file access to native:
opening, header/sector allocation, record reads/writes (including temp+rename `.mcc` for chunks
>= 256 sectors), clear, sync/close and `.mca` existence checks. Java keeps NBT parse/serialize,
compression wrappers, Paper oversized `.nbt` metadata, logging and API objects.

- `-Dcanvas.stream.region=auto|on|off` (default `auto`)
- `-Dcanvas.stream.library=/path/to/libcanvas_stream.so` overrides the bundled library.
- Fallback to the original Java path if region ABI is absent/unavailable.

### B_LINEAR format (hardcoded, managed by Blood)

The server JVM is format-blind: `RegionFileStorage` always uses `r.X.Z.b_linear`, `RegionFile`
exchanges raw NBT streams, and Blood owns compression/layout (`src/region/linear.blood`,
`cs_region_open_linear`). No format flag is needed or read. Layout: 512-byte `BLIN` v1 header with
16 bucket entries; 16 buckets × 64 slots; raw payloads are staged in `r.X.Z.b_linear.swp` via
pwrite/pread during generation/runtime, and on `flush`/`close` dirty buckets are serialized and
compressed as Zstd frames (`std.compress.zstd`) into the master `.b_linear`; the swap is removed
after close and overgrown masters are compacted on close. Existing `.mca` worlds are not
converted and are not read in B_LINEAR mode (back them up before switching). The Anvil Blood
engine/ABI remains exported for compatibility/smoke tests.

## 3. Native MC 26.1.2 noise & density-slice tape evaluator

Implemented in Blood (`src/noise/{abi,bank,eval,math,program,raw,reader}.blood`) and exposed
through `cs_noise_*` / `cs_wg_*`: immutable noise bank, compiled density tape, one-call slice
evaluation with lazy per-Y memoization, DAG sharing, `RANGE_CHOICE` short-circuit and zero
allocation during evaluation. Bit-exact `double` math (Blood emits `-ffp-contract=off`).

- `-Dcanvas.stream.noise=auto|on|off` (default `auto`)
- `-Dcanvas.stream.noise.verify=true` debug dual-run (not for benchmarks).

Java integration lives in `io.canvasmc.canvas.stream.{StreamNative,NativeZlib,RegionStreamNative,NoiseNative}`
and the density/noise/region patches. Unsupported tape ops/spline/End stay on the Java path, and
blended chunks stay Java.

## Layout

- `package.blood` — Blood package (`zencanvas.blood.native`, all `cs_*` C ABI exports)
- `src/zlib/`, `src/region/`, `src/noise/` — modular Blood implementations
- `include/canvas_stream_abi.h` — versioned C ABI (`CS_ABI_VERSION=1`, `CS_REGION_ABI_VERSION=1`, `CS_NOISE_ABI_VERSION=1`)
- `smoke/NativeZlibSmoke.java`, `smoke/RegionStreamSmoke.java`, `smoke/NoiseParitySmoke.java` — smoke/parity tests
- `build.sh` — builds `<out>/<os>-<arch>/libcanvas_stream.{so,dylib,dll}` with Blood

## Build

Needs Blood (`https://github.com/anomalyco/blood`, installed at `~/.blood/bin/blood` or `BLOOD_BIN`)
and Clang 16+ for Blood's native codegen.

```sh
bash native/build.sh /tmp/canvas-native
# or in the repo:
./gradlew createPaperclipJar --offline
```
