package io.canvasmc.canvas.stream.worldgen;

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
 * Panama FFM loader for the native worldgen kernels ({@code libcanvas_wg_noise}).
 *
 * <p>Phase 1 binds only {@code cs_wg_normal_noise_get}, the Calx implementation of
 * {@code NormalNoise.getValue}. When the library is unavailable the vanilla Java path runs
 * unchanged.</p>
 */
public final class WorldgenNative {
    public static final int ABI_VERSION = 1;
    public static final String PROPERTY = "canvas.worldgen.native";
    public static final String LIBRARY_PROPERTY = "canvas.worldgen.library";

    private static final Linker LINKER = Linker.nativeLinker();
    private static final Arena LIBRARY_ARENA = Arena.ofShared();
    private static final boolean AVAILABLE;
    private static final String STATUS;
    private static final MethodHandle NORMAL_NOISE_GET;
    private static final MethodHandle NORMAL_NOISE_GRID;

    static {
        boolean ok = false;
        String status = "disabled";
        MethodHandle noiseGet = null;
        MethodHandle noiseGrid = null;
        try {
            String mode = System.getProperty(PROPERTY, "off").trim().toLowerCase(Locale.ROOT);
            if ("off".equals(mode) || "false".equals(mode) || "0".equals(mode)) {
                status = "disabled (set -D" + PROPERTY + "=on to enable)";
            } else if (!"auto".equals(mode) && !"on".equals(mode) && !"true".equals(mode) && !"1".equals(mode)) {
                status = "unknown -D" + PROPERTY + " value '" + mode + "'";
            } else {
                Path path = resolveLibrary();
                if (path == null) {
                    status = "no bundled worldgen library for " + platform();
                } else {
                    SymbolLookup lookup = SymbolLookup.libraryLookup(path, LIBRARY_ARENA);
                    MethodHandle abi = LINKER.downcallHandle(
                        find(lookup, "cs_wg_abi_version"),
                        FunctionDescriptor.of(ValueLayout.JAVA_INT),
                        Linker.Option.critical(true)
                    );
                    int version = (int) abi.invokeExact();
                    if (version != ABI_VERSION) {
                        status = "ABI mismatch: library=" + version + ", expected=" + ABI_VERSION;
                    } else {
                        noiseGet = LINKER.downcallHandle(
                            find(lookup, "cs_wg_normal_noise_get"),
                            FunctionDescriptor.of(
                                ValueLayout.JAVA_DOUBLE,
                                ValueLayout.ADDRESS, ValueLayout.JAVA_DOUBLE,
                                ValueLayout.JAVA_DOUBLE, ValueLayout.JAVA_DOUBLE
                            ),
                            Linker.Option.critical(true)
                        );
                        noiseGrid = LINKER.downcallHandle(
                            find(lookup, "cs_wg_normal_noise_grid"),
                            FunctionDescriptor.of(
                                ValueLayout.JAVA_INT,
                                ValueLayout.ADDRESS,
                                ValueLayout.JAVA_DOUBLE, ValueLayout.JAVA_DOUBLE, ValueLayout.JAVA_DOUBLE,
                                ValueLayout.JAVA_DOUBLE, ValueLayout.JAVA_DOUBLE, ValueLayout.JAVA_DOUBLE,
                                ValueLayout.JAVA_INT, ValueLayout.JAVA_INT, ValueLayout.JAVA_INT,
                                ValueLayout.ADDRESS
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
        NORMAL_NOISE_GET = noiseGet;
        NORMAL_NOISE_GRID = noiseGrid;
    }

    private WorldgenNative() {
    }

    public static boolean isAvailable() {
        return AVAILABLE;
    }

    public static String status() {
        return STATUS;
    }

    public static double normalNoiseGet(final MemorySegment descriptor, final double x, final double y, final double z) {
        try {
            return (double) NORMAL_NOISE_GET.invokeExact(descriptor, x, y, z);
        } catch (Throwable t) {
            throw new IllegalStateException("cs_wg_normal_noise_get failed", t);
        }
    }

    public static int normalNoiseGrid(final MemorySegment descriptor,
                                      final double x0, final double y0, final double z0,
                                      final double dx, final double dy, final double dz,
                                      final int nx, final int ny, final int nz,
                                      final double[] output) {
        MemorySegment outSegment = MemorySegment.ofArray(output);
        try {
            return (int) NORMAL_NOISE_GRID.invokeExact(descriptor, x0, y0, z0, dx, dy, dz, nx, ny, nz, outSegment);
        } catch (Throwable t) {
            throw new IllegalStateException("cs_wg_normal_noise_grid failed", t);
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
        String resource = "/native/worldgen/" + platform + "/" + libraryName(platform);
        try (InputStream in = WorldgenNative.class.getResourceAsStream(resource)) {
            if (in == null) {
                return null;
            }
            byte[] bytes = in.readAllBytes();
            String digest = HexFormat.of().formatHex(MessageDigest.getInstance("SHA-256").digest(bytes)).substring(0, 16);
            Path dir = Path.of(System.getProperty("java.io.tmpdir"), "canvas-worldgen-native");
            Files.createDirectories(dir);
            Path target = dir.resolve(digest + "-" + libraryName(platform));
            if (!Files.isRegularFile(target) || Files.size(target) != bytes.length) {
                Path temp = Files.createTempFile(dir, "libcanvas_wg_noise-", ".tmp");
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
            return "canvas_wg_noise.dll";
        }
        if (platform.startsWith("macos")) {
            return "libcanvas_wg_noise.dylib";
        }
        return "libcanvas_wg_noise.so";
    }
}
