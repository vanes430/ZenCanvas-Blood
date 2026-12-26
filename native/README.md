# Native stream codec (Panama FFM)

This directory holds ZenCanvas-Calx's small native bridge to Calx's `std.zlib`
implementation (`vendor/calx_zlib.c`, lifted unchanged from the Calx runtime).

## Scope

Only **zlib-wrapped deflate** — `RegionFileVersion` id 2 / `"deflate"`, the default
`region-file-compression` — is bound, through three C functions in
`include/canvas_stream_abi.h`:

- `cs_zlib_bound`
- `cs_zlib_deflate`
- `cs_zlib_inflate`

Java calls them with `java.lang.foreign` (`io.canvasmc.canvas.stream.StreamNative` /
`NativeZlib`). Gzip, none and LZ4 region streams, the region/layout engine, NBT streaming
and rescue journal are **not** part of this binding; they stay on the existing Java
implementation.

## Layout

- `include/canvas_stream_abi.h` — versioned C ABI (`CS_ABI_VERSION = 1`).
- `src/canvas_stream_zlib.c` — shim; provides `cx_alloc`/`cx_free` and error/limit mapping.
- `vendor/calx_zlib.c` — Calx runtime codec (MIT, see header notice).
- `vendor/calx_rt.h` — Calx runtime declarations needed by `calx_zlib.c` (MIT).
- `smoke/NativeZlibSmoke.java` — CI smoke check (no JUnit dependency).
- `build.sh` — builds `<out>/<os>-<arch>/libcanvas_stream.{so,dylib,dll}`.

## Build integration

`canvas-server`'s Gradle `buildNativeStream` task runs `native/build.sh` and packs the result
into the jar under `native/<os>-<arch>/`. Run it directly with:

```sh
bash native/build.sh /tmp/canvas-native
```

## Runtime controls

- `-Dcanvas.stream.native=auto|on|off` (default `auto`: use the bundled library when present
  for the current platform).
- `-Dcanvas.stream.library=/path/to/libcanvas_stream.so` overrides the bundled resource.
- `-Dcanvas.stream.deflateLevel=6` sets the deflate level (0–9, default 6), matching vanilla's
  default.

If the library is missing, fails to load, or reports an ABI mismatch, `RegionFileVersion`
falls back to the JDK zlib streams. Existing region files (compression ids 1–4) stay
byte-compatible because libdeflate emits standard zlib streams. Inflated chunks are capped at
32 MiB, matching Calcite's `INFLATE_LIMIT`.

## Provenance / license

- `vendor/calx_zlib.c` / `vendor/calx_rt.h`: Calx runtime (MIT, Copyright (c) 2026 Elliot); the
  deflate parser follows libdeflate (MIT, Copyright 2016 Eric Biggers, 2024 Google LLC), notice
  retained in the file header. Calcite (MIT) and Calx (MIT) are compatible with ZenCanvas's
  GPL-3.0.
