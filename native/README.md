# Native stream layer (Panama FFM)

ZenCanvas-Calx's native streaming layer lives in **one** shared library, `libcanvas_stream`, built
from C + Calx's `std.zlib` runtime (`vendor/calx_zlib.c`) and called from Java 25 through Panama
FFM. It covers two pieces:

## 1. zlib deflate codec (`std.zlib`)

`RegionFileVersion` id 2 (`"deflate"`, the default `region-file-compression`) uses libdeflate via
`cs_zlib_bound` / `cs_zlib_deflate` / `cs_zlib_inflate`. Gzip/none/LZ4 remain Java.

- `-Dcanvas.stream.native=auto|on|off` (default `auto`)
- `-Dcanvas.stream.deflateLevel=0..9` (default 6)
- 32 MiB inflate cap, JDK-compatible error mapping, automatic fallback to JDK streams.

## 2. Native Anvil region streaming (`.mca` + `.mcc`)

Implemented in `src/canvas_stream_region.c` and exposed as:

- `cs_region_open/close/flush`
- `cs_region_get/put/clear/has/exists`
- `cs_region_file_exists`

When enabled, `RegionFile` and `RegionFileStorage` delegate **all** region file access to native:
opening, header/sector allocation, reading records, writing records (including temp+rename `.mcc`
for chunks >= 256 sectors), clear, sync/close and `.mca` existence checks. Java keeps NBT parsing /
serialization, compression wrappers (using native zlib for deflate), Paper oversized `.nbt` metadata,
logging and API objects — but never opens/reads/writes `.mca` contents or stats `.mca` paths.

- `-Dcanvas.stream.region=auto|on|off` (default `auto`: use native when the library has the region ABI)
- `-Dcanvas.stream.library=/path/to/libcanvas_stream.so` overrides the bundled library.
- If the region ABI is absent/unavailable, `RegionFile` falls back to the original Java path.

## Layout

- `include/canvas_stream_abi.h` — versioned C ABI (`CS_ABI_VERSION=1`, `CS_REGION_ABI_VERSION=1`).
- `src/canvas_stream_zlib.c` / `vendor/calx_zlib.c` + `vendor/calx_rt.h` — zlib shim + Calx std.zlib (MIT).
- `src/canvas_stream_region.c` — native Anvil region engine (POSIX; skipped on Windows).
- `smoke/NativeZlibSmoke.java`, `smoke/RegionStreamSmoke.java` — CI smoke tests used by `native/smoke.sh`/workflow.
- `build.sh` — builds `<out>/<os>-<arch>/libcanvas_stream.{so,dylib,dll}`.

## Build integration

`canvas-server`'s Gradle `buildNativeStream` task runs `native/build.sh` and packs the result under
`native/<os>-<arch>/` inside the server jar. Run it directly with:

```sh
bash native/build.sh /tmp/canvas-native
```

## Provenance / license

`vendor/calx_zlib.c` / `vendor/calx_rt.h` are from the Calx runtime (MIT, Copyright (c) 2026 Elliot);
the deflate parser follows libdeflate (MIT, notice retained). Calcite/Calx (MIT), libdeflate (MIT)
and ZenCanvas (GPL-3.0) are compatible licenses.
