package io.canvasmc.canvas.stream;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.EOFException;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.lang.foreign.MemorySegment;
import java.lang.foreign.ValueLayout;
import java.util.Arrays;

/**
 * Native zlib (deflate) codec backed by Calx's {@code std.zlib} implementation through
 * Panama FFM. This is the fast path for {@code RegionFileVersion.VERSION_DEFLATE} (id 2);
 * callers still fall back to JDK streams when {@link #isEnabled()} is false.
 */
public final class NativeZlib {
    /** Calcite's region inflate cap (32 MiB); decompressed chunks must not exceed it. */
    public static final int INFLATE_LIMIT = 32 * 1024 * 1024;

    private static final int DEFLATE_LEVEL = clampLevel(Integer.getInteger("canvas.stream.deflateLevel", 6));
    private static final ThreadLocal<MemorySegment> OUT_LENGTH =
        ThreadLocal.withInitial(() -> MemorySegment.ofArray(new long[1]));
    private static final ThreadLocal<byte[]> DEFLATE_SCRATCH =
        ThreadLocal.withInitial(() -> new byte[64 * 1024]);
    private static final ThreadLocal<byte[]> INFLATE_INPUT_SCRATCH =
        ThreadLocal.withInitial(() -> new byte[128 * 1024]);

    // Mirrors canvas_stream_abi.h.
    private static final int CS_OK = 0;
    private static final int CS_ERR_INVALID_ARG = -1;
    private static final int CS_ERR_CORRUPT = -3;
    private static final int CS_ERR_TRUNCATED = -4;
    private static final int CS_ERR_CHECKSUM = -5;
    private static final int CS_ERR_DICTIONARY = -6;
    private static final int CS_ERR_TOO_LARGE = -7;

    private NativeZlib() {
    }

    public static boolean isEnabled() {
        return StreamNative.isAvailable();
    }

    public static String status() {
        return StreamNative.status();
    }

    public static InputStream inputStream(InputStream in) {
        return new NativeInflaterInputStream(in, INFLATE_LIMIT);
    }

    public static OutputStream outputStream(OutputStream out) {
        return new NativeDeflaterOutputStream(out, DEFLATE_LEVEL);
    }

    public static byte[] deflate(byte[] input, int level) throws IOException {
        if (!isEnabled()) {
            throw new IOException("native zlib is not enabled");
        }
        int checkedLevel = clampLevel(level);
        long bound = StreamNative.bound(input.length);
        if (bound <= 0 || bound > Integer.MAX_VALUE) {
            throw new IOException("invalid native deflate bound: " + bound);
        }
        byte[] out = new byte[(int) bound];
        MemorySegment inSegment = MemorySegment.ofArray(input);
        MemorySegment outSegment = MemorySegment.ofArray(out);
        MemorySegment lengthSegment = OUT_LENGTH.get();
        lengthSegment.set(ValueLayout.JAVA_LONG, 0, 0L);
        int status = StreamNative.deflate(checkedLevel, inSegment, input.length, outSegment, out.length, lengthSegment);
        if (status != CS_OK) {
            throw new IOException("native zlib deflate failed (" + statusName(status) + ")");
        }
        long written = lengthSegment.get(ValueLayout.JAVA_LONG, 0);
        if (written < 0 || written > out.length) {
            throw new IOException("native zlib deflate returned invalid length " + written);
        }
        return written == out.length ? out : Arrays.copyOf(out, (int) written);
    }

    /** Compresses buf[off..off+len) and writes the zlib stream to out using a thread-local scratch buffer. */
    public static void deflateWrite(final OutputStream out, final byte[] buf, final int off, final int len, final int level) throws IOException {
        if (!isEnabled()) {
            throw new IOException("native zlib is not enabled");
        }
        int checkedLevel = clampLevel(level);
        long bound = StreamNative.bound(len);
        if (bound <= 0 || bound > Integer.MAX_VALUE) {
            throw new IOException("invalid native deflate bound: " + bound);
        }
        byte[] scratch = DEFLATE_SCRATCH.get();
        if (scratch.length < (int) bound) {
            scratch = new byte[(int) bound];
            DEFLATE_SCRATCH.set(scratch);
        }
        MemorySegment inSegment = MemorySegment.ofArray(buf);
        if (off != 0 || len != buf.length) {
            inSegment = inSegment.asSlice(off, len);
        }
        MemorySegment outSegment = MemorySegment.ofArray(scratch);
        MemorySegment lengthSegment = OUT_LENGTH.get();
        lengthSegment.set(ValueLayout.JAVA_LONG, 0, 0L);
        int status = StreamNative.deflate(checkedLevel, inSegment, len, outSegment, scratch.length, lengthSegment);
        if (status != CS_OK) {
            throw new IOException("native zlib deflate failed (" + statusName(status) + ")");
        }
        long written = lengthSegment.get(ValueLayout.JAVA_LONG, 0);
        if (written < 0 || written > scratch.length) {
            throw new IOException("native zlib deflate returned invalid length " + written);
        }
        out.write(scratch, 0, (int) written);
    }

    public static byte[] inflate(byte[] input, int limit) throws IOException {
        return inflate(input, 0, input.length, limit);
    }

    public static byte[] inflate(byte[] input, int off, int len, int limit) throws IOException {

        if (!isEnabled()) {
            throw new IOException("native zlib is not enabled");
        }
        if (limit < 0) {
            throw new IllegalArgumentException("negative inflate limit");
        }
        // Start with a sensible guess and double on TOO_LARGE until the limit is reached.
        int capacity = Math.min(limit, Math.max(256, len * 8 + 4096));
        MemorySegment baseIn = MemorySegment.ofArray(input);
        MemorySegment inSegment = (off == 0 && len == input.length) ? baseIn : baseIn.asSlice(off, len);
        while (true) {
            byte[] out = new byte[capacity];
            MemorySegment outSegment = MemorySegment.ofArray(out);
            MemorySegment lengthSegment = OUT_LENGTH.get();
            lengthSegment.set(ValueLayout.JAVA_LONG, 0, 0L);
            int status = StreamNative.inflate(inSegment, len, outSegment, out.length, lengthSegment, limit);
            if (status == CS_OK) {
                long produced = lengthSegment.get(ValueLayout.JAVA_LONG, 0);
                if (produced < 0 || produced > out.length) {
                    throw new IOException("native zlib inflate returned invalid length " + produced);
                }
                return produced == out.length ? out : Arrays.copyOf(out, (int) produced);
            }
            if (status == CS_ERR_TOO_LARGE) {
                if (capacity < limit) {
                    long doubled = Math.max((long) capacity * 2, capacity + 1);
                    capacity = (int) Math.min(limit, doubled);
                    continue;
                }
                throw tooLarge(limit);
            }
            throw mapInflateError(status, limit);
        }
    }

    private static IOException mapInflateError(int status, int limit) {
        return switch (status) {
            case CS_ERR_TOO_LARGE -> tooLarge(limit);
            case CS_ERR_TRUNCATED -> new EOFException("Unexpected end of ZLIB input stream");
            case CS_ERR_CHECKSUM -> new IOException("incorrect data check");
            case CS_ERR_DICTIONARY -> new IOException("Preset dictionary is required to read this stream");
            case CS_ERR_CORRUPT -> new IOException("Corrupt zlib stream");
            case CS_ERR_INVALID_ARG -> new IOException("invalid native zlib argument");
            default -> new IOException("native zlib inflate failed (" + statusName(status) + ")");
        };
    }

    private static IOException tooLarge(int limit) {
        return new IOException("Chunk inflates past " + limit + " bytes");
    }

    private static String statusName(int status) {
        return switch (status) {
            case CS_ERR_INVALID_ARG -> "invalid argument";
            case CS_ERR_CORRUPT -> "corrupt";
            case CS_ERR_TRUNCATED -> "truncated";
            case CS_ERR_CHECKSUM -> "checksum";
            case CS_ERR_DICTIONARY -> "dictionary";
            case CS_ERR_TOO_LARGE -> "too large";
            default -> "status " + status;
        };
    }

    private static int clampLevel(int level) {
        if (level < 0 || level > 9) {
            throw new IllegalArgumentException("zlib level must be 0..9, got " + level);
        }
        return level;
    }

    private static final class NativeDeflaterOutputStream extends OutputStream {
        private final OutputStream out;
        private final int level;
        private byte[] buffer = new byte[8192];
        private int count;
        private boolean closed;

        private NativeDeflaterOutputStream(OutputStream out, int level) {
            this.out = out;
            this.level = level;
        }

        private void ensureCapacity(final int extra) {
            int needed = this.count + extra;
            if (needed > this.buffer.length) {
                long grown = Math.max((long) needed, (long) this.buffer.length * 2);
                this.buffer = java.util.Arrays.copyOf(this.buffer, (int) Math.min(Integer.MAX_VALUE, grown));
            }
        }

        @Override
        public void write(int b) throws IOException {
            if (this.closed) {
                throw new IOException("Stream closed");
            }
            this.ensureCapacity(1);
            this.buffer[this.count++] = (byte) b;
        }

        @Override
        public void write(byte[] b, int off, int len) throws IOException {
            if (this.closed) {
                throw new IOException("Stream closed");
            }
            this.ensureCapacity(len);
            System.arraycopy(b, off, this.buffer, this.count, len);
            this.count += len;
        }

        @Override
        public void flush() throws IOException {
            // Compression happens on close so the native call sees the whole chunk stream.
        }

        @Override
        public void close() throws IOException {
            if (this.closed) {
                return;
            }
            this.closed = true;
            try {
                NativeZlib.deflateWrite(this.out, this.buffer, 0, this.count, this.level);
            } finally {
                this.out.close();
            }
        }
    }

    private static final class NativeInflaterInputStream extends InputStream {
        private final InputStream source;
        private final int limit;
        private InputStream decoded;
        private boolean closed;

        private NativeInflaterInputStream(InputStream source, int limit) {
            this.source = source;
            this.limit = limit;
        }

        private void ensureDecoded() throws IOException {
            if (this.decoded != null) {
                return;
            }
            if (this.closed) {
                throw new IOException("Stream closed");
            }
            byte[] scratch = INFLATE_INPUT_SCRATCH.get();
            int total = 0;
            try (InputStream in = this.source) {
                while (true) {
                    if (total == scratch.length) {
                        scratch = java.util.Arrays.copyOf(scratch, scratch.length * 2);
                        INFLATE_INPUT_SCRATCH.set(scratch);
                    }
                    int n = in.read(scratch, total, scratch.length - total);
                    if (n < 0) {
                        break;
                    }
                    total += n;
                }
            }
            // NBT/de-chunk parsing reads byte-by-byte; ByteArrayInputStream's synchronized
            // methods show up hot in chunk-load profiles, so use a small unsynchronized view.
            this.decoded = new FastByteArrayInputStream(NativeZlib.inflate(scratch, 0, total, this.limit));
        }

        @Override
        public int read() throws IOException {
            this.ensureDecoded();
            return this.decoded.read();
        }

        @Override
        public int read(byte[] b, int off, int len) throws IOException {
            this.ensureDecoded();
            return this.decoded.read(b, off, len);
        }

        @Override
        public int available() throws IOException {
            if (this.decoded != null) {
                return this.decoded.available();
            }
            return 0;
        }

        @Override
        public void close() throws IOException {
            if (this.closed) {
                return;
            }
            this.closed = true;
            this.source.close();
            this.decoded = null;
        }
    }

    /** Unsynchronized byte-array input stream for decoded chunk NBT payloads. */
    private static final class FastByteArrayInputStream extends InputStream {
        private final byte[] buf;
        private int pos;
        private final int count;

        private FastByteArrayInputStream(byte[] buf) {
            this.buf = buf;
            this.count = buf.length;
        }

        @Override
        public int read() {
            return this.pos < this.count ? this.buf[this.pos++] & 0xFF : -1;
        }

        @Override
        public int read(byte[] b, int off, int len) {
            if (b == null) {
                throw new NullPointerException();
            }
            if (off < 0 || len < 0 || len > b.length - off) {
                throw new IndexOutOfBoundsException();
            }
            if (len == 0) {
                return 0;
            }
            int avail = this.count - this.pos;
            if (avail <= 0) {
                return -1;
            }
            int n = Math.min(len, avail);
            System.arraycopy(this.buf, this.pos, b, off, n);
            this.pos += n;
            return n;
        }

        @Override
        public long skip(long n) {
            if (n <= 0) {
                return 0;
            }
            int avail = this.count - this.pos;
            int skipped = (int) Math.min(n, avail);
            this.pos += skipped;
            return skipped;
        }

        @Override
        public int available() {
            return this.count - this.pos;
        }
    }
}
