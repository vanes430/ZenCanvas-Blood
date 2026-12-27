# ZenCanvas-Blood

A fork of ZenCanvas (CanvasMC 26.1.2) whose **native stream layer is written in Blood** (not C).
The server JVM is format-blind: Blood owns region storage, compression, and the native noise
evaluator.

## Project Info

- **Native Blood library** (`native/`, package `zencanvas.blood.native`, ~2,629+ LOC):
  - native noise and density-slice tape evaluator (`f32 sample_and_lerp` + zero-copy `Improved` pointer math; **1.55x** faster than Java in `NoiseParitySmoke` microbench, **22,496** comparisons with `1e-3` tolerance and non-finite mismatch guard)
  - native **B_LINEAR** region backend (hardcoded; no Anvil/zlib fallback backend, `region-file-compression` ignored)
  - native **CNBT** flat-slab codec (`cs_nbt_*`: zero-allocation validator + modified UTF-8 check + round-trip encode) with safe Panama FFM bridge (`NbtStreamNative.java`)
- **B_LINEAR storage**: `r.X.Z.b_linear`, 16×64 chunk buckets, Zstd compression via Blood
  `std.compress.zstd`, raw NBT payloads staged through `.b_linear.swp`, coalesced single-write header flush, reusable compaction buffer, auto-compaction on close, swap journal preserved on failed close.
- **Chunk-load optimizations**: single-pass block counting, palette remap cache, fast chunk-read
  stream, single-call 64 KiB thread-local FFM region reads, fast-path `has_linear_locked`, `r.data` pre-reserve on bucket load, parallel region close.
- **Compatibility verified**: **Worlds 4.6.1** (`worlds:testworld` fresh + force-load, 31 `.b_linear` files, 0 errors), clean restart verified across 109 `.b_linear` files (123.32 MB, 0 bad `BLIN`, 0 `.swp`, 0 `.mca`).
- **Base: Minecraft 26.1.2** (do not port 26.4-only APIs or legacy Linear formats).

### Benchmark (Chunky radius 2000 = 63,001 chunks)

Same recipe for both sides: Amazon Corretto 25.0.5.1, 16-core EPYC 9354, 31 GB RAM, AFFINITY
scheduler, `-Xms4G -Xmx4G -XX:+AlwaysPreTouch -XX:+UseParallelGC`,
`--add-modules=jdk.incubator.vector`, aggressive chunk system always enabled, RCON polling 0.2 s.

| Metric | Original 26.1.2 | ZenCanvas-Blood B_LINEAR | Result |
|---|---:|---:|---|
| Fresh — wall | 146.20 s | **133.08 s** | Blood faster by 13.12 s |
| Fresh — wall CPS | 430.9 | **473.4** | Blood ahead by 42.5 CPS |
| Fresh region size | 580.9 MB | **391.48 MB** | Blood saves 189.42 MB |
| Force-load — wall | 17.13 s | **16.53 s** | Blood faster by 0.60 s |
| Force-load — wall CPS | 3,677 | **3,811** (4,023.8 live) | Blood ahead by 134 CPS |
| Errors | 0 | 0 | None on both sides |

### Build & Run

Requires **Blood 0.0.23+** (`https://github.com/anomalyco/blood`, default `~/.blood/bin/blood` or
`BLOOD_BIN`), **Clang 16+**, and `lld`.

```bash
./gradlew applyAllPatches
./gradlew createPaperclipJar
# jar: canvas-server/build/libs/canvas-paperclip-26.1.2.local-SNAPSHOT.jar
```

```bash
/opt/corretto-25/bin/java \
  --add-modules=jdk.incubator.vector \
  -Xms4G -Xmx4G -XX:+AlwaysPreTouch -XX:+UseParallelGC \
  -jar server.jar --nogui
```

Native build only: `bash native/build.sh /tmp/canvas-native`. See `native/README.md` for the native
layer and `native/smoke/` for the smoke tests (`RegionStreamSmoke`, `NoiseParitySmoke`, `NbtStreamSmoke`).

**Storage note:** ZenCanvas-Blood hardcodes **B_LINEAR**; old `.mca` worlds are not converted or
read in this mode (back them up first). A clean shutdown flushes and compacts; an unclean crash replays the journaled `.swp` on next open. Native noise and B_LINEAR are both always enabled; B_LINEAR is the only
native region format and has no flag.

**License:** follows upstream **GNU GPL-3.0**; Blood is MIT. Provenance details are in
`native/README.md`.

---

![title](./canvas_title.png)

[![License: GPL-3.0](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)  
[![GitHub stars](https://img.shields.io/github/stars/CraftCanvasMC/Canvas)](https://github.com/CraftCanvasMC/Canvas)  
[![GitHub forks](https://img.shields.io/github/forks/CraftCanvasMC/Canvas)](https://github.com/CraftCanvasMC/Canvas)  

CanvasMC is a high performance fork of Folia aiming to provide a stable and consistent region threading environment, alongside tons
of optimizations and performance features for large scale servers.

---
[![bStats Graph Data](https://bstats.org/signatures/server-implementation/Canvas.svg)](https://bstats.org/plugin/server-implementation/Canvas)
---

## Features & Highlights

### Alternative Scheduler
- Canvas provides a scheduler written by the team called the `AFFINITY` scheduler, which contains configurable features that increase performance immensely.

### Optimized Chunk Generation
- Canvas replaces a rewritten chunk system pool, providing further optimizations that help with scaling and single-threaded throughput

### Extensive Configuration
- Fine-tune aspects of your server with fully documented configuration options and performance settings.

### Proper Region Profiling
- Canvas introduces a full Spark profiler that is fully compatible with region threading, replacing the limited Folia profiling engine.

### Powerful and Optimized
- By fixing **numerous** Folia bugs and crashes, Canvas delivers a high-performance, stable, and reliable experience.

---

## Getting Started

### Downloading & Running

1. Download the latest server JAR from the **Downloads** page on [canvasmc.io](https://canvasmc.io/downloads/canvas).  
2. Launch using Java (Java 25+ required) with your preferred arguments and configuration.

### Building from Source

**Requirements:**

- Java 25
- Git (configured with name/email)

**Common build commands:**

```bash
./gradlew applyAllPatches # Applies all patches to construct the Canvas source
./gradlew createPaperclipJar # Creates the paperclip jar
./gradlew runDev # Starts a development server locally
```

## Documentation & Resources

* **Official Documentation**: [https://docs.canvasmc.io](https://docs.canvasmc.io)
* **Community & Support**: Join the Canvas [Discord](https://canvasmc.io/discord)
* **Issue Tracker / Contributing**: Use this GitHub repo for reporting bugs, proposing features, and submitting pull requests
* **Donations / Sponsorship**: Support development on [Ko-fi](https://ko-fi.com/dueris)

---

## Contributing

We welcome many forms of contributions:

* Code (bug fixes, features)
* Documentation improvements
* Testing & bug reporting
* Community help & support
* Donations to help support the developers

See the [Canvas Contributing Guide](https://docs.canvasmc.io/guides/developers/contributing/canvas/) for more detail.

---

## Compatibility & Notes

* Canvas is a fork of **Folia** and is *not* a drop-in replacement for Purpur, Paper, or other non-Folia forks. It is intended primarily for environments already using Folia or Folia-based forks.
* The project adheres strictly to Folia’s threading and safety rules and does *not* permit bypassing them.

---

## License

This project is licensed under the **GNU General Public License v3.0 (GPL-3.0)**.

---

## Acknowledgments & Inspiration

Canvas incorporates patches inspired by or derived from other high-performance projects (e.g. **Lithium**, **Leaf**), along with its own custom optimizations.
