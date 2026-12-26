# ZenCanvas-Blood

Fork ZenCanvas (CanvasMC 26.1.2) dengan **native stream layer ditulis di Blood** (bukan C).
JVM bersifat format-blind: Blood yang mengatur region storage, kompresi, dan evaluator noise native.

## Info Proyek

- **Native Blood library** (`native/`, package `zencanvas.blood.native`):
  - zlib-wrapped deflate via `std.compress.deflate`
  - native noise & density-slice tape evaluator, **22.496 bit-exact** vs Java
  - native region: Anvil engine + **B_LINEAR** (hardcoded; tanpa flag format)
- **B_LINEAR storage**: `r.X.Z.b_linear`, bucket 16×64, kompresi Zstd via Blood
  `std.compress.zstd`, payload raw NBT di-stage lewat `.b_linear.swp`, auto-compaction saat close.
- **Chunk-load optimization**: single-pass block counting, palette remap cache, fast chunk read
  stream, zero-copy zlib ABI slices, FFM scratch cleanup.
- **Base: Minecraft 26.1.2** (jangan port API 26.4 atau format Linear legacy).

### Benchmark (Chunky radius 2000 = 63.001 chunk)

Resep sama kedua sisi: Amazon Corretto 25.0.5.1, 16-core EPYC 9354, 31 GB RAM, AFFINITY scheduler,
`-Xms4G -Xmx4G -XX:+AlwaysPreTouch -XX:+UseParallelGC`, `--add-modules=jdk.incubator.vector`,
`-DCanvas.AggressiveChunkSystem=true`, polling RCON 0,2 s.

| Metrik | Original 26.1.2 | ZenCanvas-Blood B_LINEAR | Hasil |
|---|---:|---:|---|
| Fresh — wall | 146,20 s | **140,01 s** | Blood lebih cepat 6,19 s |
| Fresh — CPS wall | 430,9 | **450,0** | Blood unggul 19,1 CPS |
| Ukuran fresh | 580,9 MB | **391,5 MB** | Blood lebih hemat 189,4 MB |
| Force-load — wall | 17,13 s | **14,67 s** | Blood lebih cepat 2,46 s |
| Force-load — CPS wall | 3.677 | **4.294** | Blood unggul 617 CPS |
| Error | 0 | 0 | Keduanya tanpa error |

### Build & Run

Butuh **Blood 0.0.23+** (`https://github.com/anomalyco/blood`, default `~/.blood/bin/blood` atau
`BLOOD_BIN`), **Clang 16+**, dan `lld`.

```bash
./gradlew applyAllPatches
./gradlew createPaperclipJar
# jar: canvas-server/build/libs/canvas-paperclip-26.1.2.local-SNAPSHOT.jar
```

```bash
/opt/corretto-25/bin/java \
  --add-modules=jdk.incubator.vector \
  -DCanvas.AggressiveChunkSystem=true \
  -Xms4G -Xmx4G -XX:+AlwaysPreTouch -XX:+UseParallelGC \
  -jar server.jar --nogui
```

Build native saja: `bash native/build.sh /tmp/canvas-native`. Detail layer native ada di
`native/README.md`; smoke test ada di `native/smoke/` (`NativeZlibSmoke`, `RegionStreamSmoke`,
`NoiseParitySmoke`).

**Catatan storage:** ZenCanvas-Blood memakai **B_LINEAR** hardcoded; world `.mca` lama tidak
dikonversi dan tidak dibaca pada mode ini (backup dulu). Shutdown bersih melakukan flush dan
compaction; crash dapat kehilangan write swap yang belum di-flush. Toggle native stream
(`-Dcanvas.stream.native`, `-Dcanvas.stream.noise`, `-Dcanvas.stream.region`) tetap ada untuk
fallback/debug; pemilihan format B_LINEAR tidak memakai flag.

**Lisensi:** mengikuti upstream **GNU GPL-3.0**; Blood MIT. Detail provenance ada di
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
