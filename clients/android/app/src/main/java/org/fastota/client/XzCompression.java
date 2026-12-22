package org.fastota.client;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import org.tukaani.xz.LZMA2Options;
import org.tukaani.xz.XZ;
import org.tukaani.xz.XZInputStream;
import org.tukaani.xz.XZOutputStream;
import static org.fastota.client.Protocol.*;

/** Runs only in the file worker, before the user starts the transfer. */
final class XzCompression {
    private static final int MIB = 1 << 20;

    static Plan choose(Image image, String product, long capacity, boolean zl, byte[] base,
                       boolean compact, boolean xz, Selection policy, byte[] sidecar) {
        Plan plan = Protocol.choose(image, product, capacity, zl, base, compact, xz, policy, sidecar);
        if (!xz || policy == Selection.DELTA) return plan;
        if (plan.mode == XZ01) {
            // The external stream has passed the structural and per-block CRC
            // checks. Verify the actual decoded bytes before trusting it.
            if (matches(plan.wire, image.raw)) return plan;
            Plan fallback = Protocol.choose(image, product, capacity, zl, base, compact, false, policy, null);
            plan = new Plan(fallback.mode, fallback.wire, Fault.XZ);
        }
        Runtime rt = Runtime.getRuntime();
        return improve(image, plan, rt.maxMemory() - (rt.totalMemory() - rt.freeMemory()));
    }

    static Plan improve(Image image, Plan current, long spareBytes) {
        if (image.raw.length > 2 * MIB || spareBytes < 24L * MIB ||
                ((current.mode == DP01 || current.mode == DP02) &&
                        current.wire.length <= image.raw.length / 8)) return current;
        try {
            LZMA2Options options = new LZMA2Options(spareBytes >= 40L * MIB ? 6 : 3);
            options.setDictSize(MIB);
            options.setLcLp(3, 1);
            options.setPb(1);
            long reserve = 10L * MIB + 3L * image.raw.length;
            if (spareBytes < reserve + 1024L * options.getEncoderMemoryUsage()) return current;
            ByteArrayOutputStream out = new ByteArrayOutputStream(current.wire.length);
            byte[] header = new byte[4];
            put(header, 0, image.raw.length);
            out.write(header);
            try (XZOutputStream encoder = new XZOutputStream(out, options, XZ.CHECK_CRC32)) {
                encoder.write(image.raw);
            }
            if (out.size() >= current.wire.length) return current;
            byte[] wire = out.toByteArray();
            xzStream(wire, 4, image.raw);
            if (!matches(wire, image.raw)) return current;
            return new Plan(XZ01, wire, current.skipped);
        } catch (IOException | Invalid unavailable) {
            return current;
        }
    }

    private static boolean matches(byte[] wire, byte[] raw) {
        byte[] chunk = new byte[8192];
        try (XZInputStream decoder = new XZInputStream(
                new ByteArrayInputStream(wire, 4, wire.length - 4), 4096)) {
            int at = 0;
            for (int n; (n = decoder.read(chunk)) != -1;) {
                if (n <= 0 || n > raw.length - at) return false;
                for (int i = 0; i < n; i++) if (chunk[i] != raw[at++]) return false;
            }
            return at == raw.length;
        } catch (IOException invalid) {
            return false;
        }
    }
}
