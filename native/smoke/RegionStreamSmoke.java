import io.canvasmc.canvas.stream.RegionStreamNative;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Arrays;
import java.util.Random;

/** CI smoke test for the native Anvil region streaming engine. */
public final class RegionStreamSmoke {
    public static void main(String[] args) throws Exception {
        if (!RegionStreamNative.isEnabled()) {
            throw new AssertionError("native region streaming not available: " + RegionStreamNative.status());
        }
        Path dir = Files.createTempDirectory("canvas-region-smoke");
        Path path = dir.resolve("r.0.0.mca");
        byte[] payload = new byte[50_000];
        new Random(7).nextBytes(payload);
        byte[] record = new byte[5 + payload.length];
        record[0] = 0; record[1] = 0; record[2] = (byte) ((payload.length + 1) >> 8); record[3] = (byte) (payload.length + 1);
        record[4] = 2; // deflate id; smoke treats payload as opaque bytes
        System.arraycopy(payload, 0, record, 5, payload.length);

        long handle = RegionStreamNative.open(path, dir, true, 2);
        try {
            RegionStreamNative.write(handle, 3, -4, record);
            if (!RegionStreamNative.hasChunk(handle, 3, -4)) throw new AssertionError("hasChunk false");
            if (!RegionStreamNative.chunkExists(handle, 3, -4)) throw new AssertionError("chunkExists false");
            RegionStreamNative.ChunkData got = RegionStreamNative.read(handle, 3, -4);
            if (got == null) throw new AssertionError("read null");
            if (got.versionId() != 2 || got.external()) throw new AssertionError("bad version/external");
            if (!Arrays.equals(got.payload(), payload)) throw new AssertionError("payload mismatch");
            RegionStreamNative.flush(handle);

            // external .mcc path (>= 256 sectors)
            byte[] big = new byte[1_100_000];
            new Random(9).nextBytes(big);
            byte[] bigRecord = new byte[5 + big.length];
            int sl = big.length + 1;
            bigRecord[0] = (byte) (sl >> 24); bigRecord[1] = (byte) (sl >> 16); bigRecord[2] = (byte) (sl >> 8); bigRecord[3] = (byte) sl;
            bigRecord[4] = 4;
            System.arraycopy(big, 0, bigRecord, 5, big.length);
            RegionStreamNative.write(handle, 5, 6, bigRecord);
            if (!Files.isRegularFile(dir.resolve("c.5.6.mcc"))) throw new AssertionError("missing .mcc");
            RegionStreamNative.ChunkData bigGot = RegionStreamNative.read(handle, 5, 6);
            if (bigGot == null || !bigGot.external() || bigGot.versionId() != 4 || !Arrays.equals(bigGot.payload(), big)) {
                throw new AssertionError("external read mismatch");
            }
            RegionStreamNative.clear(handle, 5, 6);
            if (Files.exists(dir.resolve("c.5.6.mcc"))) throw new AssertionError(".mcc not deleted on clear");
            RegionStreamNative.clear(handle, 3, -4);
            if (RegionStreamNative.hasChunk(handle, 3, -4)) throw new AssertionError("still present after clear");
        } finally {
            RegionStreamNative.close(handle);
        }
        // reopen and verify empty header survives
        long handle2 = RegionStreamNative.open(path, dir, false, 2);
        if (RegionStreamNative.hasChunk(handle2, 3, -4) || RegionStreamNative.hasChunk(handle2, 5, 6)) {
            throw new AssertionError("data present after reopen");
        }
        RegionStreamNative.close(handle2);
        System.out.println("RegionStreamSmoke OK (mca=" + Files.size(path) + " bytes)");
    }
}
