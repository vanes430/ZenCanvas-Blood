import io.canvasmc.canvas.stream.worldgen.WorldgenNative;

/** Minimal CI load check for the optional native worldgen library. */
public final class WorldgenAbiSmoke {
    public static void main(String[] args) {
        System.setProperty("canvas.worldgen.native", "on");
        if (!WorldgenNative.isAvailable()) {
            throw new AssertionError("native worldgen not available: " + WorldgenNative.status());
        }
        System.out.println("native worldgen: " + WorldgenNative.status());
    }
}
