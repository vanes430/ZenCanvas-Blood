package io.canvasmc.canvas.stream.worldgen;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertTrue;

import java.lang.reflect.Field;
import java.util.Random;
import net.minecraft.util.RandomSource;
import net.minecraft.world.level.levelgen.synth.NormalNoise;
import net.minecraft.world.level.levelgen.synth.PerlinNoise;
import org.junit.jupiter.api.Test;

/** Bit-exact parity between the Calx NormalNoise kernel and the Java PerlinNoise path. */
public class NormalNoiseParityTest {
    private static final double INPUT_FACTOR = 1.0181268882175227;

    @Test
    public void normalNoiseMatchesJavaBitForBit() throws Exception {
        System.setProperty("canvas.worldgen.native", "on");
        assertTrue(WorldgenNative.isAvailable(), "native worldgen library not loaded: " + WorldgenNative.status());

        Field firstField = NormalNoise.class.getDeclaredField("first");
        Field secondField = NormalNoise.class.getDeclaredField("second");
        Field valueFactorField = NormalNoise.class.getDeclaredField("valueFactor");
        firstField.setAccessible(true);
        secondField.setAccessible(true);
        valueFactorField.setAccessible(true);

        double[][] amplitudesList = {
            {1},
            {1, 1},
            {1, 1, 1, 1},
            {0.5, 0.25, 0.125},
            {1, 0, 1, 0.5, 0.25, 0.125}
        };
        long checksum = 0;
        for (int seed = 0; seed < 8; seed++) {
            for (double[] amplitudes : amplitudesList) {
                RandomSource random = RandomSource.create(seed * 1009L + amplitudes.length);
                NormalNoise normal = NormalNoise.create(random, -4, amplitudes);
                PerlinNoise first = (PerlinNoise) firstField.get(normal);
                PerlinNoise second = (PerlinNoise) secondField.get(normal);
                double valueFactor = valueFactorField.getDouble(normal);

                Random points = new Random(seed * 31L + amplitudes.length);
                for (int i = 0; i < 400; i++) {
                    double x = (points.nextDouble() - 0.5) * 30_000_000.0;
                    double y = (points.nextDouble() - 0.5) * 20_000.0;
                    double z = (points.nextDouble() - 0.5) * 30_000_000.0;
                    if ((i & 7) == 0) {
                        x = Math.rint(x / 64.0) * 64.0 + (points.nextDouble() - 0.5);
                        y = Math.rint(y / 8.0) * 8.0 + (points.nextDouble() - 0.5);
                        z = Math.rint(z / 64.0) * 64.0 + (points.nextDouble() - 0.5);
                    }
                    double expected = (first.getValue(x, y, z)
                        + second.getValue(x * INPUT_FACTOR, y * INPUT_FACTOR, z * INPUT_FACTOR)) * valueFactor;
                    double actual = normal.getValue(x, y, z);
                    assertEquals(Double.doubleToRawLongBits(expected), Double.doubleToRawLongBits(actual),
                        "mismatch seed=" + seed + " octaves=" + amplitudes.length + " point=" + x + "," + y + "," + z
                            + " expected=" + expected + " actual=" + actual);
                    checksum += Double.doubleToRawLongBits(actual);
                }
            }
        }
        assertTrue(checksum != 0);
    }

    @Test
    public void batchGridMatchesJavaBitForBit() throws Exception {
        System.setProperty("canvas.worldgen.native", "on");
        assertTrue(WorldgenNative.isAvailable(), "native worldgen library not loaded: " + WorldgenNative.status());
        Field firstField = NormalNoise.class.getDeclaredField("first");
        Field secondField = NormalNoise.class.getDeclaredField("second");
        Field valueFactorField = NormalNoise.class.getDeclaredField("valueFactor");
        firstField.setAccessible(true);
        secondField.setAccessible(true);
        valueFactorField.setAccessible(true);

        NormalNoise normal = NormalNoise.create(RandomSource.create(12345L), -4, new double[]{1.0, 0.5, 0.25, 0.125});
        PerlinNoise first = (PerlinNoise) firstField.get(normal);
        PerlinNoise second = (PerlinNoise) secondField.get(normal);
        double valueFactor = valueFactorField.getDouble(normal);
        double xzScale = 0.37;
        double yScale = 0.73;

        // Slice shape: 1 x 25 x 1, y step = cellHeight * yScale
        double[] slice = new double[25];
        double sx = 128.0 * xzScale;
        double sy = (-64 * 8) * yScale;
        double sz = -32.0 * xzScale;
        assertTrue(normal.canvas$fillNativeGrid(slice, sx, sy, sz, 0.0, 8.0 * yScale, 0.0, 1, 25, 1));
        for (int i = 0; i < slice.length; i++) {
            double bx = 128.0;
            double by = (-64 + i) * 8.0;
            double bz = -32.0;
            double expected = (first.getValue(bx * xzScale, by * yScale, bz * xzScale)
                + second.getValue(bx * xzScale * INPUT_FACTOR, by * yScale * INPUT_FACTOR, bz * xzScale * INPUT_FACTOR)) * valueFactor;
            assertEquals(Double.doubleToRawLongBits(expected), Double.doubleToRawLongBits(slice[i]), "slice index " + i);
        }

        // Cell shape: nx=4, ny=8 (descending y), nz=4
        double[] cell = new double[128];
        double cx = 16.0 * xzScale;
        double cy = (48.0 + 7.0) * yScale;
        double cz = 32.0 * xzScale;
        assertTrue(normal.canvas$fillNativeGrid(cell, cx, cy, cz, xzScale, -yScale, xzScale, 4, 8, 4));
        int index = 0;
        for (int y = 7; y >= 0; y--) {
            for (int x = 0; x < 4; x++) {
                for (int z = 0; z < 4; z++, index++) {
                    double bx = 16.0 + x;
                    double by = 48.0 + y;
                    double bz = 32.0 + z;
                    double expected = (first.getValue(bx * xzScale, by * yScale, bz * xzScale)
                        + second.getValue(bx * xzScale * INPUT_FACTOR, by * yScale * INPUT_FACTOR, bz * xzScale * INPUT_FACTOR)) * valueFactor;
                    assertEquals(Double.doubleToRawLongBits(expected), Double.doubleToRawLongBits(cell[index]), "cell index " + index);
                }
            }
        }
    }
}
