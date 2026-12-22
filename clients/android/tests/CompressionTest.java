package org.fastota.client;

import java.io.ByteArrayInputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Arrays;
import org.tukaani.xz.XZInputStream;
import static org.fastota.client.Protocol.*;
import static org.fastota.client.ProtocolTest.*;

public final class CompressionTest {
    public static void main(String[] files) throws Exception {
        Image image = new Image(makeImage(false));
        Plan raw = new Plan(RAW, image.raw, null);
        Plan zipped = XzCompression.choose(image, image.product, image.raw.length, false, null,
                                           false, true, Selection.AUTO, null);
        check(zipped.mode == XZ01 && zipped.wire.length < image.raw.length);
        check(XzCompression.improve(image, raw, 8L << 20) == raw);
        check(XzCompression.improve(image, raw, 27L << 20).mode == XZ01);
        check(XzCompression.choose(image, image.product, image.raw.length, true, null, false,
                                    false, Selection.AUTO, null).mode == ZL01);
        check(XzCompression.choose(image, image.product, image.raw.length, false, null, false,
                                    false, Selection.AUTO, null).mode == RAW);
        Plan shortPatch = new Plan(DP02, new byte[72], null);
        check(XzCompression.improve(image, shortPatch, 64L << 20) == shortPatch);
        rejects(Fault.SIDECAR, () -> XzCompression.choose(image, image.product, image.raw.length,
                true, null, true, true, Selection.DELTA, null));
        rejects(Fault.PRODUCT, () -> XzCompression.choose(image, "other", image.raw.length,
                true, null, false, true, Selection.AUTO, null));
        byte[] bad = xzSidecar(image);
        bad[72 + 30] ^= 1;
        resign(bad);
        Plan recovered = XzCompression.choose(image, image.product, image.raw.length, false, null,
                                             false, true, Selection.FULL, bad);
        check(recovered.skipped == Fault.XZ && recovered.mode == XZ01);
        check(Arrays.equals(recovered.wire, zipped.wire));
        for (String file : files) {
            Image app = new Image(Files.readAllBytes(Path.of(file)));
            Plan auto = XzCompression.choose(app, app.product, app.raw.length, true, null,
                                              false, true, Selection.AUTO, null);
            check(auto.mode == XZ01 && auto.wire.length < app.compressed.length);
            check(u32(auto.wire, 0) == app.raw.length);
            try (XZInputStream in = new XZInputStream(
                    new ByteArrayInputStream(auto.wire, 4, auto.wire.length - 4), 4096)) {
                check(Arrays.equals(in.readAllBytes(), app.raw));
            }
            System.out.println("Input " + app.raw.length + " ZL01 " + app.compressed.length
                               + " XZ01 " + auto.wire.length);
        }
        System.out.println("Auto compression checks passed " + checks);
    }
}
