package io.canvasmc.canvas.stream;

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
 * Panama FFM loader for the small native zlib codec ({@code libcanvas_stream}).
 *
 * <p>Only {@code cs_abi_version}, {@code cs_zlib_bound}, {@code cs_zlib_deflate} and
 * {@code cs_zlib_inflate} are bound, and only for zlib-wrapped deflate (region compression
 * id 2). When the library is unavailable the caller falls back to JDK streams; nothing
 * else in the server depends on this class.</p>
 */
public final class StreamNative {
    public static final int ABI_VERSION = 1;
    public static final String PROPERTY = "canvas.stream.native";
    public static final String LIBRARY_PROPERTY = "canvas.stream.library";

    private static final Linker LINKER = Linker.nativeLinker();
    private static final Arena LIBRARY_ARENA = Arena.ofShared();
    private static final boolean AVAILABLE;
    private static final String STATUS;
    private static final MethodHandle DEFLATE;
    private static final MethodHandle INFLATE;
    private static final MethodHandle BOUND;

    static {
        boolean ok = false;
        String status = "disabled";
        MethodHandle deflate = null;
        MethodHandle inflate = null;
        MethodHandle bound = null;
        try {
            String mode = System.getProperty(PROPERTY, "auto").trim().toLowerCase(Locale.ROOT);
            if ("off".equals(mode) || "false".equals(mode) || "0".equals(mode)) {
                status = "disabled by -D" + PROPERTY + "=off";
            } else if (!"auto".equals(mode) && !"on".equals(mode) && !"true".equals(mode) && !"1".equals(mode)) {
                status = "unknown -D" + PROPERTY + " value '" + mode + "'";
            } else {
                Path path = resolveLibrary();
                if (path == null) {
                    status = "no bundled library for " + platform();
                } else {
                    SymbolLookup lookup = SymbolLookup.libraryLookup(path, LIBRARY_ARENA);
                    MethodHandle abi = LINKER.downcallHandle(
                        find(lookup, "cs_abi_version"),
                        FunctionDescriptor.of(ValueLayout.JAVA_INT),
                        Linker.Option.critical(true)
                    );
                    int version = (int) abi.invokeExact();
                    if (version != ABI_VERSION) {
                        status = "ABI mismatch: library=" + version + ", expected=" + ABI_VERSION;
                    } else {
                        bound = LINKER.downcallHandle(
                            find(lookup, "cs_zlib_bound"),
                            FunctionDescriptor.of(ValueLayout.JAVA_LONG, ValueLayout.JAVA_LONG),
                            Linker.Option.critical(true)
                        );
                        deflate = LINKER.downcallHandle(
                            find(lookup, "cs_zlib_deflate"),
                            FunctionDescriptor.of(
                                ValueLayout.JAVA_INT,
                                ValueLayout.JAVA_INT,
                                ValueLayout.ADDRESS, ValueLayout.JAVA_LONG,
                                ValueLayout.ADDRESS, ValueLayout.JAVA_LONG,
                                ValueLayout.ADDRESS
                            ),
                            Linker.Option.critical(true)
                        );
                        inflate = LINKER.downcallHandle(
                            find(lookup, "cs_zlib_inflate"),
                            FunctionDescriptor.of(
                                ValueLayout.JAVA_INT,
                                ValueLayout.ADDRESS, ValueLayout.JAVA_LONG,
                                ValueLayout.ADDRESS, ValueLayout.JAVA_LONG,
                                ValueLayout.ADDRESS, ValueLayout.JAVA_LONG
                            ),
                            Linker.Option.critical(true)
                        );
                        ok = true;
                        status = "enabled (" + path.getFileName() + ", abi=" + version + ")";
                    }
                }
            }
        } catch (Throwable t) {
            status = "load failed: " + t.getClass().getSimpleName() + ": " + t.getMessage();
            ok = false;
        }
        AVAILABLE = ok;
        STATUS = status;
        DEFLATE = deflate;
        INFLATE = inflate;
        BOUND = bound;
    }

    private StreamNative() {
    }

    public static boolean isAvailable() {
        return AVAILABLE;
    }

    public static String status() {
        return STATUS;
    }

    static long bound(long inputLength) {
        try {
            return (long) BOUND.invokeExact(inputLength);
        } catch (Throwable t) {
            throw new IllegalStateException("cs_zlib_bound failed", t);
        }
    }

    static int deflate(int level, MemorySegment in, long inLength, MemorySegment out, long outCapacity, MemorySegment outLength) {
        try {
            return (int) DEFLATE.invokeExact(level, in, inLength, out, outCapacity, outLength);
        } catch (Throwable t) {
            throw new IllegalStateException("cs_zlib_deflate failed", t);
        }
    }

    static int inflate(MemorySegment in, long inLength, MemorySegment out, long outCapacity, MemorySegment outLength, long limit) {
        try {
            return (int) INFLATE.invokeExact(in, inLength, out, outCapacity, outLength, limit);
        } catch (Throwable t) {
            throw new IllegalStateException("cs_zlib_inflate failed", t);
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
        try (InputStream in = StreamNative.class.getResourceAsStream(resource)) {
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
