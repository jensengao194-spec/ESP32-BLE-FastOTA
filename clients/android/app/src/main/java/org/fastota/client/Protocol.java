package org.fastota.client;

import java.io.ByteArrayOutputStream;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayDeque;
import java.util.Arrays;
import java.util.UUID;
import java.nio.ByteBuffer;
import java.util.zip.CRC32;
import java.util.zip.DataFormatException;
import java.util.zip.Deflater;
import java.util.zip.Inflater;

/** Wire format and offline checks. No Android dependency. */
final class Protocol {
    static final int RAW = 1, ZL01 = 6, DP01 = 7, DP02 = 8, XZ01 = 10;
    static final int IDLE=0, HEADER=1, CONFIRM=2, PREPARE=3, RECEIVE=4, VERIFY=5, READY=6, ERROR=7;
    static final int FILE_LIMIT = 8 * 1024 * 1024;

    enum Selection { AUTO, FULL, DELTA }
    enum Fault {
        IMAGE, CHECKSUM, HASH, PRODUCT, SIZE, PATCH, XZ, BASE, UNSUPPORTED, LARGER,
        SIDECAR, MODE, STATUS, ACK
    }
    static final class Invalid extends IllegalArgumentException {
        final Fault fault;
        Invalid(Fault reason) { super(reason.name()); fault = reason; }
    }
    static void require(boolean ok, Fault f) { if (!ok) throw new Invalid(f); }
    static int u16(byte[] p, int i) { return (p[i]&255) | ((p[i+1]&255)<<8); }
    static long u32(byte[] p, int i) { return u16(p,i) | (long)u16(p,i+2)<<16; }
    static void put(byte[] p, int i, int n) {
        for (int k=0; k<4; k++) p[i+k]=(byte)(n >>> (k*8));
    }
    static byte[] sha(byte[] p, int count) {
        try {
            MessageDigest md=MessageDigest.getInstance("SHA-256");
            md.update(p,0,count);
            return md.digest();
        } catch (NoSuchAlgorithmException impossible) { throw new AssertionError(impossible); }
    }
    static String hex(byte[] digest) {
        StringBuilder s=new StringBuilder();
        for (byte b : digest) s.append("0123456789ABCDEF".charAt((b&255)>>4))
                              .append("0123456789ABCDEF".charAt(b&15));
        return s.toString();
    }
    static String ascii(byte[] p, int i, int length) {
        return new String(p,i,length,StandardCharsets.US_ASCII);
    }
    static String field(byte[] p, int i) {
        int end=i;
        while (end<i+32 && p[end]!=0) end++;
        require(end>i && end<i+32,Fault.IMAGE);
        return ascii(p,i,end-i);
    }
    static final class Image {
        final byte[] raw, hash, compressed;
        final String version, product;
        Image(byte[] p) {
            int n=p.length;
            require(n>=32+256+16+32 && n<=FILE_LIMIT && (p[0]&255)==0xe9 && u16(p,12)==5 &&
                    p[1]>=1 && p[1]<=16 && p[23]==1 && u32(p,32)==0xabcd5432L,Fault.IMAGE);
            int at=24, checksum=0xef;
            for (int i=0; i<p[1]; i++) {
                require(at+8<=n,Fault.IMAGE);
                long size=u32(p,at+4);
                at+=8;
                require(size<=n-at && (size&3)==0 && (i!=0 || size>=256),Fault.IMAGE);
                int end=at+(int)size;
                while (at<end) checksum ^= p[at++]&255;
            }
            int checkAt=at|15;
            require(checkAt+33==n,Fault.IMAGE);
            require((p[checkAt]&255)==checksum,Fault.CHECKSUM);
            require(Arrays.equals(sha(p,n-32),Arrays.copyOfRange(p,n-32,n)),Fault.HASH);
            version=field(p,48);
            product=field(p,80);
            require(product.matches("[ -~]+"),Fault.PRODUCT);
            raw=p;
            hash=sha(p,n);
            compressed=zlib(p);
        }
    }
    static byte[] zlib(byte[] raw) {
        Deflater z=new Deflater(9);
        try {
            ByteArrayOutputStream out=new ByteArrayOutputStream();
            byte[] buf=new byte[16384];
            put(buf,0,raw.length);
            out.write(buf,0,4);
            z.setInput(raw);
            z.finish();
            while (!z.finished()) out.write(buf,0,z.deflate(buf));
            return out.toByteArray();
        } finally { z.end(); }
    }

    static final class Plan {
        final int mode;
        final byte[] wire;
        final Fault skipped;
        Plan(int mode,byte[] wire,Fault skipped) {
            this.mode=mode; this.wire=wire; this.skipped=skipped;
        }
    }
    static Plan choose(Image img, String product, long capacity, boolean zl, byte[] base,
                       boolean compact, byte[] sidecar) {
        return choose(img,product,capacity,zl,base,compact,false,Selection.AUTO,sidecar);
    }
    static Plan choose(Image img, String product, long capacity, boolean zl, byte[] base,
                       boolean compact, boolean xz, Selection selection, byte[] sidecar) {
        require(img.product.equals(product),Fault.PRODUCT);
        require(img.raw.length<=capacity,Fault.SIZE);
        int fullMode=zl && img.compressed.length<img.raw.length?ZL01:RAW;
        byte[] full=fullMode==ZL01?img.compressed:img.raw;
        Fault skipped=null;
        boolean fullSidecar=sidecar!=null && sidecar.length>=4 && ascii(sidecar,0,4).equals("XZ01");
        if (sidecar!=null && (selection!=Selection.FULL || fullSidecar)) {
            try {
                require(sidecar.length>=72 && sidecar.length<=FILE_LIMIT,Fault.PATCH);
                String type=ascii(sidecar,0,4);
                if (type.equals("XZ01")) {
                    require(selection!=Selection.DELTA,Fault.MODE);
                    require(xz,Fault.UNSUPPORTED);
                    require(sidecar.length>104,Fault.XZ);
                    require(Arrays.equals(img.hash,Arrays.copyOfRange(sidecar,4,36)),Fault.HASH);
                    byte[] wire=Arrays.copyOfRange(sidecar,68,sidecar.length);
                    require(Arrays.equals(sha(wire,wire.length),Arrays.copyOfRange(sidecar,36,68)),Fault.HASH);
                    require(u32(wire,0)==img.raw.length,Fault.SIZE);
                    xzStream(wire,4,img.raw);
                    require(wire.length<full.length,Fault.LARGER);
                    return new Plan(XZ01,wire,null);
                }
                boolean dp2=type.equals("DP02");
                require(dp2 || type.equals("DP01"),Fault.PATCH);
                require(sidecar.length>104,Fault.PATCH);
                require(!dp2 || compact,Fault.UNSUPPORTED);
                require(Arrays.equals(img.hash,Arrays.copyOfRange(sidecar,4,36)),Fault.HASH);
                byte[] wire=Arrays.copyOfRange(sidecar,68,sidecar.length);
                require(Arrays.equals(sha(wire,wire.length),Arrays.copyOfRange(sidecar,36,68)),Fault.HASH);
                require(u32(wire,0)==img.raw.length,Fault.SIZE);
                require(base!=null && Arrays.equals(base,Arrays.copyOfRange(wire,4,36)),Fault.BASE);
                require(wire.length<full.length,Fault.LARGER);
                records(wire,img.raw.length,capacity,dp2);
                return new Plan(dp2?DP02:DP01,wire,null);
            } catch (Invalid invalid) { skipped=invalid.fault; }
        }
        if (selection==Selection.DELTA) throw new Invalid(skipped==null?Fault.SIDECAR:skipped);
        return new Plan(fullMode,full,skipped);
    }

    static void xzStream(byte[] p,int start,byte[] target) {
        int end=p.length;
        require(target.length>0 && start<=end-32,Fault.XZ);
        require((p[start]&255)==0xfd && (p[start+1]&255)==0x37 &&
                (p[start+2]&255)==0x7a && (p[start+3]&255)==0x58 &&
                (p[start+4]&255)==0x5a && p[start+5]==0,Fault.XZ);
        int flags0=p[start+6]&255, flags1=p[start+7]&255;
        require(flags0==0 && flags1==1 && u32(p,start+8)==crc32(p,start+6,2),Fault.XZ);
        int footer=end-12;
        require(p[footer+10]==0x59 && p[footer+11]==0x5a &&
                u32(p,footer)==crc32(p,footer+4,6) &&
                p[footer+8]==p[start+6] && p[footer+9]==p[start+7],Fault.XZ);
        long indexSize=(u32(p,footer+4)+1L)*4L;
        require(indexSize>=8 && indexSize<=footer-start-12L,Fault.XZ);
        int indexStart=footer-(int)indexSize;
        int indexCrc=footer-4;
        require(indexStart<indexCrc && p[indexStart]==0 &&
                u32(p,indexCrc)==crc32(p,indexStart,indexCrc-indexStart),Fault.XZ);
        int[] cursor={indexStart+1};
        long blocks=vli(p,cursor,indexCrc);
        require(blocks>0 && blocks<=65536,Fault.XZ);
        long[] unpadded=new long[(int)blocks];
        long[] unpacked=new long[(int)blocks];
        long total=0;
        for (int i=0;i<blocks;i++) {
            unpadded[i]=vli(p,cursor,indexCrc);
            unpacked[i]=vli(p,cursor,indexCrc);
            require(unpadded[i]>=12 && unpacked[i]>0 && unpacked[i]<=target.length-total,Fault.XZ);
            total+=unpacked[i];
        }
        while (cursor[0]<indexCrc) require(p[cursor[0]++]==0,Fault.XZ);
        require(cursor[0]==indexCrc && total==target.length,Fault.XZ);

        int at=start+12;
        int output=0;
        for (int i=0;i<blocks;i++) {
            long aligned=(unpadded[i]+3L)&~3L;
            require(aligned>=unpadded[i] && aligned<=indexStart-at,Fault.XZ);
            int blockStart=at;
            int headerSize=((p[at]&255)+1)*4;
            require(headerSize>=8 && headerSize<=unpadded[i]-4,Fault.XZ);
            int headerEnd=blockStart+headerSize-4;
            require(u32(p,headerEnd)==crc32(p,blockStart,headerSize-4),Fault.XZ);
            int blockFlags=p[blockStart+1]&255;
            require((blockFlags&0x3c)==0 && (blockFlags&3)==0,Fault.XZ);
            int[] h={blockStart+2};
            boolean hasCompressed=(blockFlags&0x40)!=0, hasUncompressed=(blockFlags&0x80)!=0;
            long compressed=hasCompressed?vli(p,h,headerEnd):-1;
            long uncompressed=hasUncompressed?vli(p,h,headerEnd):-1;
            long filter=vli(p,h,headerEnd);
            long properties=vli(p,h,headerEnd);
            require(filter==0x21 && properties==1 && h[0]<headerEnd,Fault.XZ);
            int dictionary=p[h[0]++]&255;
            require(dictionary<=18,Fault.XZ);
            while (h[0]<headerEnd) require(p[h[0]++]==0,Fault.XZ);
            long expectedCompressed=unpadded[i]-headerSize-4;
            require(expectedCompressed>0 && (!hasCompressed || compressed==expectedCompressed) &&
                    (!hasUncompressed || uncompressed==unpacked[i]),Fault.XZ);
            int padEnd=blockStart+(int)aligned;
            int checkStart=padEnd-4;
            int padStart=blockStart+headerSize+(int)expectedCompressed;
            for (int pad=padStart;pad<checkStart;pad++) require(p[pad]==0,Fault.XZ);
            require(unpacked[i]<=Integer.MAX_VALUE &&
                    u32(p,checkStart)==crc32(target,output,(int)unpacked[i]),Fault.XZ);
            output+=(int)unpacked[i];
            at=padEnd;
        }
        require(at==indexStart,Fault.XZ);
    }
    private static long crc32(byte[] p,int offset,int count) {
        CRC32 crc=new CRC32();
        crc.update(p,offset,count);
        return crc.getValue();
    }
    private static long vli(byte[] p,int[] cursor,int end) {
        long value=0;
        for (int i=0;i<9;i++) {
            require(cursor[0]<end,Fault.XZ);
            int b=p[cursor[0]++]&255;
            int part=b&0x7f;
            value|=(long)part<<(i*7);
            if ((b&0x80)==0) {
                require(i==0 || part!=0,Fault.XZ);
                return value;
            }
        }
        throw new Invalid(Fault.XZ);
    }

    // v1 exposes slot capacity but no exact running-image length or bytes.
    // The board must also check active-image bounds and verify the reconstructed target.
    private static void records(byte[] wire,int target,long capacity,boolean dp2) {
        Inflater z=new Inflater();
        byte[] buf=new byte[target+8192*6+1];
        int length=0;
        try {
            z.setInput(wire,36,wire.length-36);
            while (!z.finished()) {
                int n=z.inflate(buf,length,buf.length-length);
                require(n>0 || z.finished(),Fault.PATCH);
                length+=n;
            }
            require(z.getRemaining()==0,Fault.PATCH);
        } catch (DataFormatException e) { throw new Invalid(Fault.PATCH); }
        finally { z.end(); }
        int at=0, output=0, count=0;
        while (at<length) {
            require(++count<=8192 && at+6<=length,Fault.PATCH);
            long source=u32(buf,at);
            int size=u16(buf,at+4);
            at+=6;
            require(size>0 && size<=target-output,Fault.PATCH);
            boolean literal=source==0xffffffffL;
            boolean copy=dp2 && !literal && (source&0x80000000L)!=0;
            if (copy) source &= 0x7fffffffL;
            require(literal || source+size<=capacity,Fault.PATCH);
            if (!copy) at+=size;
            output+=size;
        }
        require(at==length && output==target,Fault.PATCH);
    }

    static byte[] start(Plan plan, byte[] hash, boolean fast) {
        byte[] cmd=new byte[20];
        cmd[0]=(byte)(plan.mode | (fast?128:0));
        put(cmd,1,plan.wire.length);
        System.arraycopy(hash,0,cmd,5,15);
        return cmd;
    }
    static boolean canPair(boolean fast,int mode,int size,int mtu,int preview) {
        return fast && mode==XZ01 && size>=512*1024 && mtu>=157 && preview==134;
    }
    static boolean canPairShort(boolean bothLinks,boolean fast,int mode,int size,int mtu,int preview) {
        return bothLinks && fast && mode==XZ01 && size>=128*1024 && size<512*1024 &&
                mtu>=157 && preview==134;
    }
    static byte[] pairedHeader(byte[] first,byte[] tail) {
        require(first.length==20 && (first[0]&255)==0x8a && u32(first,1)>=128*1024 &&
                tail.length==134 && tail[0]==2,Fault.STATUS);
        byte[] both=Arrays.copyOf(first,154);
        both[0]=(byte)(u32(first,1)<512*1024?0x8c:0x8b);
        System.arraycopy(tail,0,both,20,tail.length);
        return both;
    }
    static byte[] finishHeader(Image image,int mode,boolean pe,int mtu) {
        byte[] tail=finishHeader(image.hash);
        if (!pe || mtu<137 || image.raw.length<65536 || (mode!=6 && mode!=10)) return tail;
        tail=java.util.Arrays.copyOf(tail,134);
        put(tail,18,image.raw.length);
        System.arraycopy(image.raw,0,tail,22,112);
        return tail;
    }
    static byte[] finishHeader(byte[] hash) {
        byte[] cmd=new byte[18];
        cmd[0]=2;
        System.arraycopy(hash,15,cmd,1,17);
        return cmd;
    }
    static boolean committedReady(Status status,long wireLength) {
        return status.state==READY && status.error==0 && status.ack==wireLength && status.total==wireLength;
    }
    static final class Status {
        final int state, error, window, payload, slot;
        final long ack, total, capacity;
        Status(byte[] p) {
            require(p.length==20 && p[0]==1 && (p[19]&255)==0xc3,Fault.STATUS);
            state=p[1]&255; error=p[2]&255; window=p[3]&255;
            ack=u32(p,4); total=u32(p,8); capacity=u32(p,12);
            payload=u16(p,16); slot=p[18]&255;
            require(state<=ERROR && slot<=1 && capacity>0 && ack<=total &&
                    (state!=RECEIVE || (window>0 && payload>0)),Fault.STATUS);
        }
    }

    // Retry only establishment failures on the first ACL. A switch or
    // application write with an uncertain result must never be replayed.
    static int initialRetryMs(int status,int previous,boolean initial) {
        if (!initial || status!=62 || previous<0 || previous>=2) return 0;
        return previous==0?250:500;
    }

    static UUID serviceId(int id) {
        if (id<0 || id>65535) throw new IllegalArgumentException();
        return new UUID(0xfbb1000029dc4d46L | ((long)id<<32),0xb1f46c527632b45dL);
    }

    /** RB01 is versioned separately from the normal 20-byte status. */
    static final class BulkInfo {
        final Status status;
        final String product;
        final byte[] base;
        final int interval,tx,rx,dle;
        BulkInfo(byte[] p) {
            require(p!=null && (p.length==67 || p.length==99) &&
                    ascii(p,0,4).equals("RB01") && ascii(p,24,4).equals("FT01") &&
                    p[66]==(p.length==99?1:0),Fault.STATUS);
            status=new Status(Arrays.copyOfRange(p,4,24));
            interval=u16(p,28); tx=p[30]&255; rx=p[31]&255; dle=u16(p,32);
            product=field(p,34);
            require(product.matches("[ -~]+"),Fault.PRODUCT);
            for (int i=34+product.length();i<66;i++) require(p[i]==0,Fault.PRODUCT);
            base=p[66]==1?Arrays.copyOfRange(p,67,99):null;
        }
        boolean ready() { return status.state==IDLE && status.error==0; }
        boolean sameTarget(BulkInfo b) {
            return ready() && b.ready() && status.slot==b.status.slot && status.capacity==b.status.capacity
                    && product.equals(b.product) && Arrays.equals(base,b.base);
        }
    }

    /** One random service per attempt. The original link can close before or after subscription. */
    // RF01 is negotiated per session. Scores are integer wire bytes/second.
    static final class RadioHistory {
        static final long TTL = 7L*24*60*60*1000;
        final int[] rates = new int[4];
        long saved;
        RadioHistory(String value,long now) {
            if (value==null) return;
            String[] parts=value.split(",",-1);
            if (parts.length!=5) return;
            try {
                long stamp=Long.parseLong(parts[0]);
                if (stamp<=0 || stamp>now || now-stamp>TTL) return;
                int[] parsed=new int[4];
                for (int i=0;i<4;i++) {
                    parsed[i]=Integer.parseInt(parts[i+1]);
                    if (parsed[i]<0 || parsed[i]>250000) return;
                }
                System.arraycopy(parsed,0,rates,0,4);
                saved=stamp;
            } catch (NumberFormatException ignored) {}
        }
        int choose() {
            if (rates[0]<85000 || rates[0]>=148000) return 0;
            int best=0;
            for (int i=1;i<4;i++) if (rates[i]>rates[best]+2500) best=i;
            if (best!=0) return best;
            // Compare one suggestion per natural update. Never retry an image to learn.
            if (rates[1]==0) return 1;
            if (rates[0]<140000) {
                if (rates[2]==0) return 2;
                if (rates[3]==0) return 3;
            }
            return 0;
        }
        String record(int actual,int bytes,long elapsed,long now) {
            if (actual<0 || actual>=4 || bytes<768*1024 || elapsed<=0 || now<=0) return null;
            long rate=bytes*1000L/elapsed;
            if (rate<=0 || rate>250000) return null;
            // A single burst of interference should not discard a learned map.
            int old=rates[actual];
            rates[actual]=old==0?(int)rate:(3*old+(int)rate+2)/4;
            // Expire the entire comparison together, even on frequently updated boards.
            if (saved==0) saved=now;
            return saved+","+rates[0]+","+rates[1]+","+rates[2]+","+rates[3];
        }
        byte[] request(byte[] legacy,boolean warm) {
            require(legacy.length==18 && legacy[0]==9 && legacy[17]==6,Fault.STATUS);
            byte[] extended=Arrays.copyOf(legacy,19);
            extended[18]=(byte)((warm?0xb0:0xa0)+choose());
            return extended;
        }
        static int applied(byte[] snapshot) {
            require(snapshot!=null && (snapshot.length==68 || snapshot.length==100),Fault.STATUS);
            int id=snapshot[snapshot.length-1]&255;
            require(id<4 || id==255,Fault.STATUS);
            return id;
        }
    }

    static final class Handoff {
        private boolean sent,acknowledged,disconnected,subscribed,attached;
        byte[] request(UUID id) {
            require(!sent,Fault.STATUS);
            sent=true;
            return ByteBuffer.allocate(18).put((byte)9).putLong(id.getMostSignificantBits())
                    .putLong(id.getLeastSignificantBits()).put((byte)6).array();
        }
        boolean requested() { return sent; }
        void confirm() {
            require(sent && !acknowledged,Fault.STATUS);
            acknowledged=true;
        }
        boolean expectingPeer() { return acknowledged; }
        void closed() {
            require(acknowledged && !disconnected,Fault.STATUS);
            disconnected=true;
        }
        boolean subscribe(boolean selected,boolean valid) {
            if (!acknowledged || !selected || !valid || subscribed) return false;
            subscribed=true;
            return true;
        }
        boolean attach() {
            if (!disconnected || !subscribed || attached) return false;
            attached=true;
            return true;
        }
    }

    /** An accepted Android write consumes credit until its *end* is acknowledged. */
    static final class Window {
        final byte[] wire;
        final boolean fast;
        final ArrayDeque<Integer> ends=new ArrayDeque<>();
        int sent, ack, sequence, limit, payload;
        Window(byte[] bytes, boolean ft) { wire=bytes; fast=ft; }
        void update(Status status,int mtu) {
            require(status.total==wire.length && status.ack<=sent,Fault.ACK);
            if (status.ack<ack) return;
            ack=(int)status.ack;
            while (!ends.isEmpty() && ends.peek()<=ack) ends.remove();
            limit=Math.min(status.window,fast?64:32);
            payload=Math.min(status.payload,Math.min(512,mtu-3)-(fast?1:4));
            require(payload>0,Fault.STATUS);
        }
        // A full 64-packet flight takes ~220 ms at 140 kB/s. If the final
        // credit notification was lost, read Status once before normal polling.
        boolean creditStalled(long idleMs,long sincePollMs) {
            return fast && limit>0 && sent<wire.length && ends.size()>=limit &&
                    idleMs>=300 && idleMs<850 && sincePollMs>=idleMs;
        }
        boolean acknowledgeFinish(Status status) {
            require(status.total==wire.length && status.ack<=sent,Fault.ACK);
            if (status.ack!=wire.length || (status.state!=RECEIVE && status.state!=VERIFY &&
                    status.state!=READY)) return false;
            ack=sent;
            ends.clear();
            return true;
        }
        boolean canCommit(boolean paired) {
            return ack==wire.length || (paired && fast && sent==wire.length);
        }
        byte[] next() {
            if (sent==wire.length || ends.size()>=limit) return null;
            int prefix=fast?1:4, n=Math.min(payload,wire.length-sent);
            byte[] packet=new byte[prefix+n];
            if (fast) packet[0]=(byte)sequence;
            else put(packet,0,sent);
            System.arraycopy(wire,sent,packet,prefix,n);
            return packet;
        }
        void accepted(int length) {
            sent+=length-(fast?1:4);
            ends.add(sent);
            sequence++;
        }
    }
}
