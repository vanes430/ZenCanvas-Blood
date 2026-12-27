# Native stream layer (Blood)

ZenCanvas-Blood's native layer is written in **Blood** and built as one cdylib,
`libcanvas_stream` (`zencanvas.blood.native`), called from Java 25 through Panama FFM.

## 1. B_LINEAR region storage (hardcoded)

`src/region/{abi,io,linear,types}.blood` implements the only native region format:

- `r.X.Z.b_linear`: 512-byte `BLIN` v1 header, 16 buckets x 64 chunks, Zstd-compressed buckets
  (Blood `std.compress.zstd` streaming encoder with `window_log=18`).
- Writes stage raw NBT payloads in `r.X.Z.b_linear.swp` (journaled records, `pwrite_raw`), replayed
  on next open after an unclean shutdown. `flush`/`close` compresses dirty buckets and compacts
  dead blobs; the swap is removed after a clean close.
- Java is format-blind: `RegionFile` exchanges raw NBT streams and `RegionFileStorage` uses
  `.b_linear` unconditionally. There is no Anvil engine, no zlib codec, and no format flag in the
  native library.
- ABI (region v2): `cs_region_abi_version`, `cs_region_open_linear`, `cs_region_close`,
  `cs_region_get`, `cs_region_put`, `cs_region_clear`, `cs_region_has`, `cs_region_exists`,
  `cs_region_flush`, `cs_region_recover`, `cs_region_file_exists`. Region ABI v2 requires
  `cs_region_recover` for same-thread trap recovery; v1 `-Dcanvas.stream.library` overrides without
  it are rejected with an ABI mismatch instead of silently disabling region storage.

## 2. Native MC 26.1.2 noise & density-slice tape evaluator

`src/noise/{abi,bank,divine,eval,math,program,raw,reader}.blood` exports `cs_noise_*` / `cs_wg_*`:
immutable noise bank, compiled density tape, one-call slice evaluation with lazy per-Y memoization,
DAG sharing, `RANGE_CHOICE` short-circuit and zero allocation during eval, plus DivineMC-inspired
worldgen math exports (`cs_wg_biome_access_sample`, `cs_wg_biome_access_batch`,
`cs_wg_aquifer_refresh_dist`, `cs_wg_biome_search_tree_calc_args`).

## 3. Native CNBT slab codec

`src/nbt/{abi,codec,types}.blood` exports `cs_nbt_abi_version`, `cs_nbt_decode`, and `cs_nbt_encode`
(zero native allocation, caller-owned flat slab, modified UTF-8 validation, max depth 512).

Native noise is always enabled when `libcanvas_stream` is loaded (no toggle flag).
- `-Dcanvas.stream.noise.verify=true` debug dual-run.

## Layout / build

- `package.blood` — `zencanvas.blood.native`
- `src/region/`, `src/noise/`, `src/nbt/` — modular Blood implementations
- `include/canvas_stream_abi.h` — versioned C ABI
- `smoke/RegionStreamSmoke.java`, `smoke/NoiseParitySmoke.java`, `smoke/NbtStreamSmoke.java`, `smoke/DivineWorldgenSmoke.java` — CI smoke/parity tests
- `build.sh` — `blood build zencanvas.blood.native --emit cdylib --release`

Needs Blood (`https://github.com/anomalyco/blood`, default `~/.blood/bin/blood` or `BLOOD_BIN`) and
Clang 16+.

```sh
bash native/build.sh /tmp/canvas-native
./gradlew createPaperclipJar --offline
```
