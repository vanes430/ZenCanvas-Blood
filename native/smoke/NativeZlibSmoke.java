import io.canvasmc.canvas.stream.NativeZlib;
import io.canvasmc.canvas.stream.StreamNative;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.Random;
import java.util.zip.Deflater;
import java.util.zip.InflaterInputStream;

/** Tiny CI smoke test for the Panama FFM zlib (deflate) codec (no JUnit dependency). */
public final class NativeZlibSmoke {
    public static void main(String[] args) throws Exception {
        if (!StreamNative.isAvailable()) {
            throw new AssertionError("native stream not available: " + StreamNative.status());
        }
        System.out.println("native stream: " + StreamNative.status());

        byte[] text = ("ZenCanvas native zlib smoke test — repeated payload. ".repeat(500)).getBytes(StandardCharsets.UTF_8);
        Random random = new Random(42);
        byte[] noise = new byte[70_000];
        random.nextBytes(noise);

        for (byte[] payload : new byte[][]{new byte[0], text, noise, Arrays.copyOf(text, 17)}) {
            for (int level = 0; level <= 9; level++) {
                byte[] zlib = NativeZlib.deflate(payload, level);

                // native -> JDK
                assertBytes(payload, inflateJdk(zlib), "native zlib -> JDK, level " + level);
                // JDK -> native
                assertBytes(payload, NativeZlib.inflate(jdkDeflate(payload, level), NativeZlib.INFLATE_LIMIT),
                    "JDK zlib -> native, level " + level);
                // native -> native
                assertBytes(payload, NativeZlib.inflate(zlib, NativeZlib.INFLATE_LIMIT),
                    "native zlib roundtrip, level " + level);
            }
        }

        // Stream wrappers as RegionFileVersion uses them.
        ByteArrayOutputStream sink = new ByteArrayOutputStream();
        try (OutputStream out = NativeZlib.outputStream(sink)) {
            out.write(text);
        }
        try (InputStream in = NativeZlib.inputStream(new ByteArrayInputStream(sink.toByteArray()))) {
            assertBytes(text, in.readAllBytes(), "native stream wrapper");
        }

        // Corrupt and truncated inputs must fail cleanly.
        byte[] valid = NativeZlib.deflate(text, 6);
        expectIOException(() -> NativeZlib.inflate(Arrays.copyOf(valid, valid.length - 3), NativeZlib.INFLATE_LIMIT));
        byte[] corrupt = valid.clone();
        corrupt[corrupt.length - 2] ^= 0x55;
        expectIOException(() -> NativeZlib.inflate(corrupt, NativeZlib.INFLATE_LIMIT));
        expectIOException(() -> NativeZlib.inflate(valid, 16));

        System.out.println("NativeZlibSmoke OK");
    }

    private static byte[] jdkDeflate(byte[] input, int level) {
        Deflater deflater = new Deflater(level);
        deflater.setInput(input);
        deflater.finish();
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] buf = new byte[4096];
        while (!deflater.finished()) {
            int n = deflater.deflate(buf);
            out.write(buf, 0, n);
        }
        deflater.end();
        return out.toByteArray();
    }

    private static byte[] inflateJdk(byte[] input) throws IOException {
        try (InputStream in = new InflaterInputStream(new ByteArrayInputStream(input))) {
            return in.readAllBytes();
        }
    }

    private static void assertBytes(byte[] expected, byte[] actual, String what) {
        if (!Arrays.equals(expected, actual)) {
            throw new AssertionError(what + ": expected " + expected.length + " bytes, got " + actual.length);
        }
    }

    private static void expectIOException(ThrowingRunnable run) throws Exception {
        try {
            run.run();
        } catch (IOException e) {
            return;
        }
        throw new AssertionError("expected IOException");
    }

    private interface ThrowingRunnable {
        void run() throws Exception;
    }
}
