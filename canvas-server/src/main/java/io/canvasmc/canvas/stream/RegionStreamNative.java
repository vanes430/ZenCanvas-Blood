package io.canvasmc.canvas.stream;

import java.io.IOException;
import java.io.InputStream;
import java.lang.foreign.Arena;
import java.lang.foreign.FunctionDescriptor;
import java.lang.foreign.Linker;
import java.lang.foreign.MemorySegment;
import java.lang.foreign.SymbolLookup;
import java.lang.foreign.ValueLayout;
import java.lang.invoke.MethodHandle;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.security.MessageDigest;
import java.util.HexFormat;
import java.util.Locale;
import java.util.Optional;

/**
 * Panama FFM bridge to the native Anvil region streaming engine in libcanvas_stream.
 * When enabled, RegionFile delegates all .mca/.mcc reads and writes here so Java never
 * opens or touches region file contents directly.
 */
public final class RegionStreamNative {
    public static final int ABI_VERSION = 1;
    public static final String PROPERTY = "canvas.stream.region";
    public static final String LIBRARY_PROPERTY = "canvas.stream.library";
    public static final String FORMAT_PROPERTY = "canvas.region.format";

    public static final int OK = 0;
    public static final int ERR_IO = -2;
    public static final int ERR_CORRUPT = -3;
    public static final int ERR_TOO_LARGE = -7;
    public static final int ERR_NOT_FOUND = -9;

    private static final Linker LINKER = Linker.nativeLinker();
    private static final Arena LIBRARY_ARENA = Arena.ofShared();
    private static final boolean AVAILABLE;
    private static final boolean LINEAR;
    private static final String STATUS;
    private static final MethodHandle OPEN;
    private static final MethodHandle GET;
    private static final MethodHandle PUT;
    private static final MethodHandle CLEAR;
    private static final MethodHandle HAS;
    private static final MethodHandle EXISTS;
    private static final MethodHandle FLUSH;
    private static final MethodHandle CLOSE;
    private static final MethodHandle FILE_EXISTS;
    private static final MethodHandle OPEN_LINEAR;

    private static final ThreadLocal<Scratch> SCRATCH = ThreadLocal.withInitial(Scratch::new);

    public record ChunkData(byte[] payload, int versionId, boolean external) {
    }

    private static final class Scratch {
        // Heap-backed segments use the no-op global session: Arena.ofAuto()/ofShared() segments make
        // every FFM downcall acquire/release a contended SharedSession counter across worker threads.
        final MemorySegment length = MemorySegment.ofArray(new long[1]);
        final MemorySegment version = MemorySegment.ofArray(new byte[1]);
        final MemorySegment external = MemorySegment.ofArray(new int[1]);
        byte[] data = new byte[128 * 1024];
    }

    static {
        boolean ok = false;
        boolean linear = false;
        String status = "disabled";
        MethodHandle open = null, get = null, put = null, clear = null, has = null, exists = null, flush = null, close = null, fileExists = null, openLinear = null;
        try {
            String format = System.getProperty(FORMAT_PROPERTY, "anvil").trim().toLowerCase(Locale.ROOT);
            boolean wantLinear = "b_linear".equals(format) || "blinear".equals(format);
            boolean formatAnvil = "anvil".equals(format) || "mca".equals(format);
            String mode = System.getProperty(PROPERTY, "auto").trim().toLowerCase(Locale.ROOT);
            if (!wantLinear && !formatAnvil) {
                status = "unknown -D" + FORMAT_PROPERTY + " value '" + format + "'";
            } else if ("off".equals(mode) || "false".equals(mode) || "0".equals(mode)) {
                status = "disabled by -D" + PROPERTY + "=off";
            } else if (!"auto".equals(mode) && !"on".equals(mode) && !"true".equals(mode) && !"1".equals(mode)) {
                status = "unknown -D" + PROPERTY + " value '" + mode + "'";
            } else {
                Path path = resolveLibrary();
                if (path == null) {
                    status = "no bundled library for " + platform();
                } else {
                    SymbolLookup lookup = SymbolLookup.libraryLookup(path, LIBRARY_ARENA);
                    var abiSymbol = lookup.find("cs_region_abi_version");
                    if (abiSymbol.isEmpty()) {
                        status = "library has no region ABI";
                    } else {
                        MethodHandle abi = LINKER.downcallHandle(abiSymbol.get(), FunctionDescriptor.of(ValueLayout.JAVA_INT));
                        int version = (int) abi.invokeExact();
                        if (version != ABI_VERSION) {
                            status = "ABI mismatch: library=" + version + ", expected=" + ABI_VERSION;
                        } else {
                            open = LINKER.downcallHandle(
                                find(lookup, "cs_region_open"),
                                FunctionDescriptor.of(ValueLayout.JAVA_LONG, ValueLayout.ADDRESS, ValueLayout.ADDRESS, ValueLayout.JAVA_INT, ValueLayout.JAVA_INT)
                            );
                            get = LINKER.downcallHandle(
                                find(lookup, "cs_region_get"),
                                FunctionDescriptor.of(
                                    ValueLayout.JAVA_INT,
                                    ValueLayout.JAVA_LONG, ValueLayout.JAVA_INT, ValueLayout.JAVA_INT,
                                    ValueLayout.ADDRESS, ValueLayout.JAVA_LONG,
                                    ValueLayout.ADDRESS, ValueLayout.ADDRESS, ValueLayout.ADDRESS
                                ),
                                Linker.Option.critical(true)
                            );
                            put = LINKER.downcallHandle(
                                find(lookup, "cs_region_put"),
                                FunctionDescriptor.of(
                                    ValueLayout.JAVA_INT,
                                    ValueLayout.JAVA_LONG, ValueLayout.JAVA_INT, ValueLayout.JAVA_INT,
                                    ValueLayout.ADDRESS, ValueLayout.JAVA_LONG
                                ),
                                Linker.Option.critical(true)
                            );
                            clear = LINKER.downcallHandle(
                                find(lookup, "cs_region_clear"),
                                FunctionDescriptor.of(ValueLayout.JAVA_INT, ValueLayout.JAVA_LONG, ValueLayout.JAVA_INT, ValueLayout.JAVA_INT)
                            );
                            has = LINKER.downcallHandle(
                                find(lookup, "cs_region_has"),
                                FunctionDescriptor.of(ValueLayout.JAVA_INT, ValueLayout.JAVA_LONG, ValueLayout.JAVA_INT, ValueLayout.JAVA_INT)
                            );
                            exists = LINKER.downcallHandle(
                                find(lookup, "cs_region_exists"),
                                FunctionDescriptor.of(ValueLayout.JAVA_INT, ValueLayout.JAVA_LONG, ValueLayout.JAVA_INT, ValueLayout.JAVA_INT)
                            );
                            flush = LINKER.downcallHandle(
                                find(lookup, "cs_region_flush"),
                                FunctionDescriptor.of(ValueLayout.JAVA_INT, ValueLayout.JAVA_LONG)
                            );
                            close = LINKER.downcallHandle(
                                find(lookup, "cs_region_close"),
                                FunctionDescriptor.of(ValueLayout.JAVA_INT, ValueLayout.JAVA_LONG)
                            );
                            fileExists = LINKER.downcallHandle(
                                find(lookup, "cs_region_file_exists"),
                                FunctionDescriptor.of(ValueLayout.JAVA_INT, ValueLayout.ADDRESS)
                            );
                            if (wantLinear) {
                                Optional<MemorySegment> linearSymbol = lookup.find("cs_region_open_linear");
                                if (linearSymbol.isEmpty()) {
                                    status = "b_linear requested but library has no cs_region_open_linear";
                                } else {
                                    openLinear = LINKER.downcallHandle(
                                        linearSymbol.get(),
                                        FunctionDescriptor.of(ValueLayout.JAVA_LONG, ValueLayout.ADDRESS, ValueLayout.ADDRESS, ValueLayout.JAVA_INT, ValueLayout.JAVA_INT)
                                    );
                                    ok = true;
                                    linear = true;
                                    status = "enabled (" + path.getFileName() + ", abi=" + version + ", format=b_linear)";
                                }
                            } else {
                                ok = true;
                                status = "enabled (" + path.getFileName() + ", abi=" + version + ")";
                            }
                        }
                    }
                }
            }
        } catch (Throwable t) {
            status = "load failed: " + t.getClass().getSimpleName() + ": " + t.getMessage();
            ok = false;
        }
        AVAILABLE = ok;
        LINEAR = linear;
        STATUS = status;
        OPEN = open;
        GET = get;
        PUT = put;
        CLEAR = clear;
        HAS = has;
        EXISTS = exists;
        FLUSH = flush;
        CLOSE = close;
        FILE_EXISTS = fileExists;
        OPEN_LINEAR = openLinear;
    }

    private RegionStreamNative() {
    }

    public static boolean isEnabled() {
        return AVAILABLE;
    }

    public static String status() {
        return STATUS;
    }

    /** True when -Dcanvas.region.format=b_linear is active and the native library supports it. */
    public static boolean isLinear() {
        return LINEAR && AVAILABLE;
    }

    public static boolean fileExists(final Path path) {
        if (!AVAILABLE) {
            return Files.exists(path);
        }
        try (Arena arena = Arena.ofConfined()) {
            MemorySegment p = arena.allocateFrom(path.toAbsolutePath().toString());
            return ((int) FILE_EXISTS.invokeExact(p)) != 0;
        } catch (Throwable t) {
            throw new IllegalStateException("cs_region_file_exists failed", t);
        }
    }

    public static long open(final Path path, final Path folder, final boolean sync, final int versionId) throws IOException {
        if (!AVAILABLE) {
            throw new IOException("native region streaming is not enabled");
        }
        try (Arena arena = Arena.ofConfined()) {
            MemorySegment p = arena.allocateFrom(path.toAbsolutePath().toString());
            MemorySegment f = arena.allocateFrom(folder.toAbsolutePath().toString());
            long handle = LINEAR
                ? (long) OPEN_LINEAR.invokeExact(p, f, sync ? 1 : 0, versionId)
                : (long) OPEN.invokeExact(p, f, sync ? 1 : 0, versionId);
            if (handle == 0L) {
                throw new IOException("native region open failed for " + path);
            }
            return handle;
        } catch (Throwable t) {
            if (t instanceof IOException io) {
                throw io;
            }
            throw new IOException("native region open failed for " + path, t);
        }
    }

    public static ChunkData read(final long handle, final int chunkX, final int chunkZ) throws IOException {
        Scratch s = SCRATCH.get();
        while (true) {
            byte[] buf = s.data;
            s.length.set(ValueLayout.JAVA_LONG, 0L, 0L);
            int status;
            try {
                status = (int) GET.invokeExact(handle, chunkX, chunkZ, MemorySegment.ofArray(buf), (long) buf.length, s.length, s.version, s.external);
            } catch (Throwable t) {
                throw new IOException("cs_region_get failed", t);
            }
            if (status == ERR_NOT_FOUND || status == ERR_CORRUPT) {
                return null;
            }
            if (status == OK) {
                long actual = s.length.get(ValueLayout.JAVA_LONG, 0L);
                if (actual < 0 || actual > buf.length) {
                    throw new IOException("native region read returned invalid size " + actual);
                }
                int version = s.version.get(ValueLayout.JAVA_BYTE, 0L) & 0xFF;
                boolean external = s.external.get(ValueLayout.JAVA_INT, 0L) != 0;
                byte[] payload = actual == buf.length ? buf : java.util.Arrays.copyOf(buf, (int) actual);
                return new ChunkData(payload, version, external);
            }
            if (status == ERR_TOO_LARGE) {
                long needed = s.length.get(ValueLayout.JAVA_LONG, 0L);
                if (needed <= 0 || needed > Integer.MAX_VALUE) {
                    return null;
                }
                if (s.data.length < needed) {
                    long grown = Math.max(needed, Math.min(Integer.MAX_VALUE, (long) s.data.length * 2));
                    s.data = new byte[(int) grown];
                }
                continue;
            }
            throw new IOException("native region read failed (" + status + ")");
        }
    }

    public static void write(final long handle, final int chunkX, final int chunkZ, final byte[] data) throws IOException {
        write(handle, chunkX, chunkZ, data, 0, data.length);
    }

    public static void write(final long handle, final int chunkX, final int chunkZ,
                             final byte[] data, final int offset, final int length) throws IOException {
        MemorySegment seg = MemorySegment.ofArray(data);
        if (offset != 0 || length != data.length) {
            seg = seg.asSlice(offset, length);
        }
        int status;
        try {
            status = (int) PUT.invokeExact(handle, chunkX, chunkZ, seg, (long) length);
        } catch (Throwable t) {
            throw new IOException("cs_region_put failed", t);
        }
        if (status != OK) {
            throw new IOException("native region write failed (" + status + ")");
        }
    }

    public static void clear(final long handle, final int chunkX, final int chunkZ) throws IOException {
        try {
            int status = (int) CLEAR.invokeExact(handle, chunkX, chunkZ);
            if (status != OK) {
                throw new IOException("native region clear failed (" + status + ")");
            }
        } catch (Throwable t) {
            if (t instanceof IOException io) {
                throw io;
            }
            throw new IOException("cs_region_clear failed", t);
        }
    }

    public static boolean hasChunk(final long handle, final int chunkX, final int chunkZ) {
        try {
            return ((int) HAS.invokeExact(handle, chunkX, chunkZ)) != 0;
        } catch (Throwable t) {
            throw new IllegalStateException("cs_region_has failed", t);
        }
    }

    public static boolean chunkExists(final long handle, final int chunkX, final int chunkZ) {
        try {
            return ((int) EXISTS.invokeExact(handle, chunkX, chunkZ)) != 0;
        } catch (Throwable t) {
            throw new IllegalStateException("cs_region_exists failed", t);
        }
    }

    public static void flush(final long handle) throws IOException {
        try {
            int status = (int) FLUSH.invokeExact(handle);
            if (status != OK) {
                throw new IOException("native region flush failed (" + status + ")");
            }
        } catch (Throwable t) {
            if (t instanceof IOException io) {
                throw io;
            }
            throw new IOException("cs_region_flush failed", t);
        }
    }

    public static void close(final long handle) throws IOException {
        if (handle == 0L) {
            return;
        }
        try {
            int status = (int) CLOSE.invokeExact(handle);
            if (status != OK) {
                throw new IOException("native region close failed (" + status + ")");
            }
        } catch (Throwable t) {
            if (t instanceof IOException io) {
                throw io;
            }
            throw new IOException("cs_region_close failed", t);
        }
    }

    private static MemorySegment find(SymbolLookup lookup, String name) {
        Optional<MemorySegment> symbol = lookup.find(name);
        if (symbol.isEmpty()) {
            throw new LinkageError("missing native symbol " + name);
        }
        return symbol.get();
    }

    private static Path resolveLibrary() throws Exception {
        String override = System.getProperty(LIBRARY_PROPERTY, "").trim();
        if (!override.isEmpty()) {
            Path path = Path.of(override);
            if (!Files.isRegularFile(path)) {
                throw new IllegalArgumentException("library not found: " + path);
            }
            return path;
        }
        String platform = platform();
        String resource = "/native/" + platform + "/" + libraryName(platform);
        try (InputStream in = RegionStreamNative.class.getResourceAsStream(resource)) {
            if (in == null) {
                return null;
            }
            byte[] bytes = in.readAllBytes();
            String digest = HexFormat.of().formatHex(MessageDigest.getInstance("SHA-256").digest(bytes)).substring(0, 16);
            Path dir = Path.of(System.getProperty("java.io.tmpdir"), "canvas-stream-native");
            Files.createDirectories(dir);
            Path target = dir.resolve(digest + "-" + libraryName(platform));
            if (!Files.isRegularFile(target) || Files.size(target) != bytes.length) {
                Path temp = Files.createTempFile(dir, "libcanvas_stream-", ".tmp");
                try {
                    Files.write(temp, bytes);
                    try {
                        Files.move(temp, target, StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.ATOMIC_MOVE);
                    } catch (java.nio.file.AtomicMoveNotSupportedException e) {
                        Files.move(temp, target, StandardCopyOption.REPLACE_EXISTING);
                    }
                } finally {
                    Files.deleteIfExists(temp);
                }
            }
            return target;
        }
    }

    private static String platform() {
        String os = System.getProperty("os.name", "").toLowerCase(Locale.ROOT);
        String arch = System.getProperty("os.arch", "").toLowerCase(Locale.ROOT);
        String osPart;
        if (os.contains("win")) {
            osPart = "windows";
        } else if (os.contains("mac") || os.contains("darwin")) {
            osPart = "macos";
        } else if (os.contains("linux")) {
            osPart = "linux";
        } else {
            osPart = os.replaceAll("[^a-z0-9]+", "");
        }
        String archPart;
        if (arch.contains("aarch64") || arch.contains("arm64")) {
            archPart = "arm64";
        } else if (arch.contains("amd64") || arch.contains("x86_64") || arch.contains("x64")) {
            archPart = "x64";
        } else {
            archPart = arch.replaceAll("[^a-z0-9]+", "");
        }
        return osPart + "-" + archPart;
    }

    private static String libraryName(String platform) {
        if (platform.startsWith("windows")) {
            return "canvas_stream.dll";
        }
        if (platform.startsWith("macos")) {
            return "libcanvas_stream.dylib";
        }
        return "libcanvas_stream.so";
    }
}
